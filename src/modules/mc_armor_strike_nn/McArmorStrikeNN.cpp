/****************************************************************************
 * @file McArmorStrikeNN.cpp
 * PX4 (v1.17) onboard RL ArmorStrike CTBR flight mode ("Armor Strike")
 * for RMUC 2027 (DM-FC01 + RATE 1202.5 + 200 g).
 ****************************************************************************/

#include "McArmorStrikeNN.hpp"

#include <cmath>
#include <cstring>

#include <drivers/drv_hrt.h>
#include <mathlib/mathlib.h>
#include <modules/commander/px4_custom_mode.h>

McArmorStrikeNN::McArmorStrikeNN() :
	ModuleParams(nullptr),
	ScheduledWorkItem(MODULE_NAME, px4::wq_configurations::nav_and_controllers),
	_loop_perf(perf_alloc(PC_ELAPSED, MODULE_NAME ": cycle"))
{
	_param_mpc_thr_hover = param_find("MPC_THR_HOVER");
}

McArmorStrikeNN::~McArmorStrikeNN()
{
	ScheduleClear();

	if (_imu_cb_registered) {
		_sensor_combined_sub.unregisterCallback();
		_imu_cb_registered = false;
	}

	if (_sent_mode_registration && _mode_id >= 0) {
		unregisterMode();
	}

	perf_free(_loop_perf);
}

bool McArmorStrikeNN::init()
{
	// Idle at 100 Hz; high-rate IMU callback is registered only while Armor Strike is active.
	ScheduleOnInterval(10_ms);
	return true;
}

void McArmorStrikeNN::registerMode()
{
	register_ext_component_request_s req{};
	req.timestamp = hrt_absolute_time();
	strncpy(req.name, "Armor Strike", sizeof(req.name) - 1);
	req.request_id = kModeRequestId;
	req.px4_ros2_api_version = register_ext_component_request_s::LATEST_PX4_ROS2_API_VERSION;
	req.register_arming_check = true;
	req.register_mode = true;
	_register_ext_component_request_pub.publish(req);
}

void McArmorStrikeNN::unregisterMode()
{
	unregister_ext_component_s req{};
	req.timestamp = hrt_absolute_time();
	strncpy(req.name, "Armor Strike", sizeof(req.name) - 1);
	req.arming_check_id = _arming_check_id;
	req.mode_id = _mode_id;
	_unregister_ext_component_pub.publish(req);
}

void McArmorStrikeNN::checkModeRegistration()
{
	register_ext_component_reply_s reply{};
	int tries = register_ext_component_reply_s::ORB_QUEUE_LENGTH;

	while (_register_ext_component_reply_sub.update(&reply) && --tries >= 0) {
		if (reply.request_id == kModeRequestId && reply.success) {
			_arming_check_id = reply.arming_check_id;
			_mode_id = reply.mode_id;
			PX4_INFO("Armor Strike mode registered: mode_id=%d, arming_check_id=%d", _mode_id, _arming_check_id);
			// Pre-configure rates-only control mode BEFORE the pilot switches into Armor Strike
			// so Commander never activates mc_pos_control or mc_att_control on entry.
			configureRatesSetpoint();
			break;
		}
	}
}

void McArmorStrikeNN::configureRatesSetpoint()
{
	vehicle_control_mode_s cfg{};
	cfg.timestamp = hrt_absolute_time();
	cfg.source_id = static_cast<uint8_t>(_mode_id);
	cfg.flag_multicopter_position_control_enabled = false;
	cfg.flag_control_manual_enabled = false;
	cfg.flag_control_auto_enabled = false;
	cfg.flag_control_offboard_enabled = false;
	cfg.flag_control_position_enabled = false;
	cfg.flag_control_velocity_enabled = false;
	cfg.flag_control_altitude_enabled = false;
	cfg.flag_control_climb_rate_enabled = false;
	cfg.flag_control_acceleration_enabled = false;
	cfg.flag_control_attitude_enabled = false;
	cfg.flag_control_rates_enabled = true;
	cfg.flag_control_allocation_enabled = true;
	cfg.flag_control_termination_enabled = false;
	_config_control_setpoints_pub.publish(cfg);
}

void McArmorStrikeNN::replyToArmingCheck(int8_t request_id)
{
	arming_check_reply_s rep{};
	rep.timestamp = hrt_absolute_time();
	rep.request_id = request_id;
	rep.registration_id = _arming_check_id;
	rep.health_component_index = arming_check_reply_s::HEALTH_COMPONENT_INDEX_NONE;
	rep.num_events = 0;
	rep.can_arm_and_run = true;
	rep.mode_req_angular_velocity = true;
	rep.mode_req_local_position = true;
	rep.mode_req_attitude = true;
	rep.mode_req_local_alt = true;
	rep.mode_req_home_position = false;
	rep.mode_req_mission = false;
	rep.mode_req_global_position = false;
	rep.mode_req_prevent_arming = false;
	rep.mode_req_manual_control = false;
	_arming_check_reply_pub.publish(rep);
}

void McArmorStrikeNN::onModeEnter()
{
	_lpos_valid = _lpos_sub.copy(&_lpos) && _lpos.xy_valid && _lpos.z_valid;
	_att_valid = _att_sub.copy(&_att);
	_angvel_valid = _angvel_sub.copy(&_angvel);
	_battery_valid = _battery_sub.copy(&_battery);

	memset(_hist, 0, sizeof(_hist));
	memset(_prev_action, 0, sizeof(_prev_action));
	_hit_latched = false;
	_exit_requested = false;
	_exit_chain_len = 0;
	_exit_chain_idx = 0;
	_last_exit_cmd_us = 0;
	_mode_enter_us = hrt_absolute_time();
	_hit_time_us = 0;
	_handoff_ok_cycles = 0;
	_imu_peak_ms2 = 0.0f;
	_peak_fwd_vel_mps = 0.0f;
	_cmd_roll_sp = _angvel_valid ? _angvel.xyz[0] : 0.0f;
	_cmd_pitch_sp = _angvel_valid ? _angvel.xyz[1] : 0.0f;

	if (!_imu_cb_registered) {
		_imu_cb_registered = _sensor_combined_sub.registerCallback();
	}

	const matrix::Quatf q(_att.q);
	const float yaw0 = matrix::Eulerf(q).psi();
	const float cy = cosf(yaw0);
	const float sy = sinf(yaw0);

	// NED horizontal unit vectors: forward and right
	_fwd_xy_ned = matrix::Vector3f(cy, sy, 0.0f);
	const matrix::Vector3f right_xy_ned(-sy, cy, 0.0f);

	_p0_ned = matrix::Vector3f(_lpos.x, _lpos.y, _lpos.z);
	_entry_agl_m = (_lpos.dist_bottom_valid && PX4_ISFINITE(_lpos.dist_bottom)) ? _lpos.dist_bottom : (-_lpos.z);

	const float dist_m = math::constrain(_param_virt_dist.get(), 1.0f, 4.0f);
	const float lat_m = math::constrain(_param_virt_lat.get(), -0.6f, 0.6f);

	// Level-altitude virtual target in front of nose
	_p_target_ned = _p0_ned + _fwd_xy_ned * dist_m + right_xy_ned * lat_m;

	// Normal pointing outward from plate toward drone (NED: +Z is down)
	if (_param_overhang.get()) {
		// Outpost 75 deg downward-facing overhang: normal tilts 15 deg downward (+Z in NED)
		static constexpr float kCos15 = 0.9659258f;
		static constexpr float kSin15 = 0.2588190f;
		_n_target_ned = matrix::Vector3f(-kCos15 * cy, -kCos15 * sy, kSin15);

	} else {
		// Base 90 deg vertical armor plate
		_n_target_ned = matrix::Vector3f(-cy, -sy, 0.0f);
	}

	// Horizontal retreat point: 1.45 m in front of plate at exact plate height
	_p_retreat_ned = _p_target_ned - _fwd_xy_ned * 1.45f;

	// Latch hover throttle calibration at mode entry:
	// priority: ASNN_THR_HOVER (>0.05) > live hover_thrust_estimate > MPC_THR_HOVER > 0.2857
	bool used_hte = false;
	float thr_hover = _param_thr_hover.get();

	if (thr_hover <= 0.05f) {
		hover_thrust_estimate_s hte{};

		if (_hte_sub.copy(&hte) && hte.valid && PX4_ISFINITE(hte.hover_thrust)
		    && hte.hover_thrust >= 0.12f && hte.hover_thrust <= 0.65f) {
			thr_hover = hte.hover_thrust;
			used_hte = true;

		} else if (_param_mpc_thr_hover != PARAM_INVALID) {
			param_get(_param_mpc_thr_hover, &thr_hover);
		}
	}

	if (thr_hover <= 0.05f) {
		thr_hover = armor_strike_nn::kNominalHoverCtbr;
	}

	_entry_hover_thr = thr_hover;

	configureRatesSetpoint();
	PX4_INFO("Armor Strike engaged: dist=%.2fm lat=%.2fm dry=%d overhang=%d thr_hover=%.3f(hte=%d)",
		 (double)dist_m, (double)lat_m, (int)_param_dry_run.get(), (int)_param_overhang.get(),
		 (double)_entry_hover_thr, (int)used_hte);
}

void McArmorStrikeNN::onModeExit()
{
	if (_imu_cb_registered) {
		_sensor_combined_sub.unregisterCallback();
		_imu_cb_registered = false;
	}

	_exit_requested = false;
	_exit_chain_len = 0;
	_exit_chain_idx = 0;
	ScheduleOnInterval(10_ms);
}

float McArmorStrikeNN::resolveHoverThrottle() const
{
	if (_entry_hover_thr > 0.05f) {
		return _entry_hover_thr;
	}

	float thr_hover = _param_thr_hover.get();

	if (thr_hover <= 0.05f && _param_mpc_thr_hover != PARAM_INVALID) {
		param_get(_param_mpc_thr_hover, &thr_hover);
	}

	if (thr_hover <= 0.05f) {
		thr_hover = armor_strike_nn::kNominalHoverCtbr;
	}

	return thr_hover;
}

void McArmorStrikeNN::sendModeCommand(uint8_t main_mode, uint8_t sub_mode)
{
	vehicle_command_s cmd{};
	cmd.timestamp = hrt_absolute_time();
	cmd.command = vehicle_command_s::VEHICLE_CMD_DO_SET_MODE;
	cmd.param1 = 1.0f; // MAV_MODE_FLAG_CUSTOM_MODE_ENABLED
	cmd.param2 = static_cast<float>(main_mode);
	cmd.param3 = static_cast<float>(sub_mode);
	cmd.target_system = 1;
	cmd.target_component = 1;
	cmd.source_system = 1;
	cmd.source_component = 1;
	cmd.from_external = false;
	_vehicle_command_pub.publish(cmd);
}

void McArmorStrikeNN::publishSafeLevelHover(hrt_abstime now)
{
	if (_att_sub.updated()) {
		_att_valid = _att_sub.copy(&_att);
	}

	float roll_sp = 0.0f;
	float pitch_sp = 0.0f;
	float cos_tilt = 1.0f;

	if (_att_valid) {
		const matrix::Quatf q(_att.q);
		const matrix::Eulerf euler(q);
		const matrix::Dcmf R_ned_frd(q);
		cos_tilt = math::constrain(R_ned_frd(2, 2), 0.5f, 1.0f);
		roll_sp = armor_strike_nn::clampf(-4.0f * euler.phi(), -2.0f, 2.0f);
		pitch_sp = armor_strike_nn::clampf(-4.0f * euler.theta(), -2.0f, 2.0f);
	}

	const float hi = armor_strike_nn::clampf(_param_thr_max.get(), 0.25f, 0.90f);
	const float lo = armor_strike_nn::clampf(_param_thr_min.get(), 0.0f, hi - 0.05f);
	const float thrust_up = armor_strike_nn::clampf(resolveHoverThrottle() / cos_tilt, lo, hi);

	vehicle_rates_setpoint_s sp{};
	sp.timestamp = now;
	sp.roll = roll_sp;
	sp.pitch = pitch_sp;
	sp.yaw = 0.0f;
	sp.thrust_body[0] = 0.0f;
	sp.thrust_body[1] = 0.0f;
	sp.thrust_body[2] = -thrust_up;
	sp.reset_integral = false;
	_rates_sp_pub.publish(sp);
}

void McArmorStrikeNN::triggerExit(const char *reason, bool is_failsafe)
{
	if (_exit_requested) {
		return;
	}

	_exit_requested = true;
	_exit_chain_len = 0;
	_exit_chain_idx = 0;

	const ExitModeTarget kHold{PX4_CUSTOM_MAIN_MODE_AUTO, PX4_CUSTOM_SUB_MODE_AUTO_LOITER, "HOLD"};
	const ExitModeTarget kPosctl{PX4_CUSTOM_MAIN_MODE_POSCTL, PX4_CUSTOM_SUB_MODE_POSCTL_POSCTL, "POSCTL"};
	const ExitModeTarget kPosSlow{PX4_CUSTOM_MAIN_MODE_POSCTL, PX4_CUSTOM_SUB_MODE_POSCTL_SLOW, "POS_SLOW"};
	const ExitModeTarget kOffboard{PX4_CUSTOM_MAIN_MODE_OFFBOARD, 0, "OFFBOARD"};
	const ExitModeTarget kAltctl{PX4_CUSTOM_MAIN_MODE_ALTCTL, 0, "ALTCTL"};
	const ExitModeTarget kLand{PX4_CUSTOM_MAIN_MODE_AUTO, PX4_CUSTOM_SUB_MODE_AUTO_LAND, "LAND"};
	const ExitModeTarget kStab{PX4_CUSTOM_MAIN_MODE_STABILIZED, 0, "STAB"};

	auto push = [this](const ExitModeTarget &t) {
		for (uint8_t i = 0; i < _exit_chain_len; ++i) {
			if (_exit_chain[i].main_mode == t.main_mode && _exit_chain[i].sub_mode == t.sub_mode) {
				return;
			}
		}

		if (_exit_chain_len < kMaxExitChain) {
			_exit_chain[_exit_chain_len++] = t;
		}
	};

	const int32_t exit_mode = _param_exit_mode.get();

	if (exit_mode == 1) {
		push(kHold);
		push(kPosctl);
		push(kAltctl);
		push(kLand);
		push(kStab);

	} else if (exit_mode == 2) {
		push(kPosctl);
		push(kAltctl);
		push(kHold);
		push(kLand);
		push(kStab);

	} else if (exit_mode == 3) {
		push(kOffboard);
		push(kPosctl);
		push(kAltctl);
		push(kLand);
		push(kStab);

	} else {
		// AUTO_SMART: return cleanly to prior indoor/outdoor/offboard mode, then indoor-safe fallbacks
		switch (_prev_nav_state) {
		case vehicle_status_s::NAVIGATION_STATE_OFFBOARD:
			push(kOffboard);
			push(kPosctl);
			push(kAltctl);
			push(kHold);
			push(kLand);
			push(kStab);
			break;

		case vehicle_status_s::NAVIGATION_STATE_POSITION_SLOW:
			push(kPosSlow);
			push(kPosctl);
			push(kAltctl);
			push(kHold);
			push(kLand);
			push(kStab);
			break;

		case vehicle_status_s::NAVIGATION_STATE_POSCTL:
			push(kPosctl);
			push(kAltctl);
			push(kHold);
			push(kLand);
			push(kStab);
			break;

		case vehicle_status_s::NAVIGATION_STATE_ALTCTL:
			push(kAltctl);
			push(kPosctl);
			push(kHold);
			push(kLand);
			push(kStab);
			break;

		case vehicle_status_s::NAVIGATION_STATE_AUTO_LOITER:
			push(kHold);
			push(kPosctl);
			push(kAltctl);
			push(kLand);
			push(kStab);
			break;

		default:
			push(kPosctl);
			push(kHold);
			push(kAltctl);
			push(kLand);
			push(kStab);
			break;
		}
	}

	const ExitModeTarget &first = _exit_chain[0];

	if (is_failsafe) {
		PX4_WARN("Armor Strike exit (%s) -> switching to %s", reason, first.name);

	} else {
		PX4_INFO("Armor Strike handoff (%s) -> switching to %s", reason, first.name);
	}

	const hrt_abstime now = hrt_absolute_time();
	sendModeCommand(first.main_mode, first.sub_mode);
	_last_exit_cmd_us = now;
	publishSafeLevelHover(now);
}

void McArmorStrikeNN::Run()
{
	if (should_exit()) {
		ScheduleClear();

		if (_imu_cb_registered) {
			_sensor_combined_sub.unregisterCallback();
			_imu_cb_registered = false;
		}

		if (_sent_mode_registration && _mode_id >= 0) {
			unregisterMode();
		}

		exit_and_cleanup();
		return;
	}

	// Capture every full-rate IMU sample into peak detector while active so 3-8 ms collision
	// pulses can never slip between 10 ms (100 Hz) policy ticks.
	if (_imu_cb_registered && _sensor_combined_sub.update(&_sensor_combined)) {
		if (_mode_active && !_exit_requested && !_hit_latched) {
			const float a_norm = matrix::Vector3f(_sensor_combined.accelerometer_m_s2).norm();

			if (a_norm > _imu_peak_ms2) {
				_imu_peak_ms2 = a_norm;
			}
		}
	}

	const hrt_abstime now_tick = hrt_absolute_time();

	if (_imu_cb_registered && _last_policy_us != 0 && (now_tick - _last_policy_us) < 9500_us) {
		return;
	}

	_last_policy_us = now_tick;

	if (_imu_cb_registered) {
		ScheduleDelayed(20_ms); // Safety fallback if sensor_combined stops publishing
	}

	if (!_sent_mode_registration) {
		registerMode();
		_sent_mode_registration = true;
		return;
	}

	if (_mode_id < 0 || _arming_check_id < 0) {
		checkModeRegistration();
		return;
	}

	if (_arming_check_request_sub.updated()) {
		arming_check_request_s req{};

		if (_arming_check_request_sub.copy(&req)) {
			replyToArmingCheck(req.request_id);
		}
	}

	if (_parameter_update_sub.updated()) {
		parameter_update_s upd{};
		_parameter_update_sub.copy(&upd);
		updateParams();
	}

	vehicle_status_s vstatus{};

	if (_vehicle_status_sub.update(&vstatus)) {
		if (vstatus.nav_state != _mode_id) {
			_prev_nav_state = vstatus.nav_state;
		}

		const bool prev_active = _mode_active;
		_mode_active = (vstatus.nav_state == _mode_id) && (vstatus.arming_state == vehicle_status_s::ARMING_STATE_ARMED);

		if (!prev_active && _mode_active) {
			onModeEnter();

		} else if (prev_active && !_mode_active) {
			onModeExit();
		}
	}

	if (!_mode_active) {
		return;
	}

	// Never stop publishing rate setpoints until Commander actually leaves Armor Strike.
	// Hold safe level hover and step through the indoor-safe fallback chain every 100 ms.
	if (_exit_requested) {
		publishSafeLevelHover(now_tick);

		if (_exit_chain_len > 0 && (now_tick - _last_exit_cmd_us) >= 100_ms) {
			if (_exit_chain_idx + 1 < _exit_chain_len) {
				_exit_chain_idx++;
			}

			const ExitModeTarget &next = _exit_chain[_exit_chain_idx];
			PX4_WARN("Armor Strike exit retry -> switching to %s", next.name);
			sendModeCommand(next.main_mode, next.sub_mode);
			_last_exit_cmd_us = now_tick;
		}

		return;
	}

	perf_begin(_loop_perf);

	if (_lpos_sub.updated()) {
		_lpos_valid = _lpos_sub.copy(&_lpos) && _lpos.xy_valid && _lpos.z_valid;
	}

	if (_att_sub.updated()) {
		_att_valid = _att_sub.copy(&_att);
	}

	if (_angvel_sub.updated()) {
		_angvel_valid = _angvel_sub.copy(&_angvel);
	}

	if (_battery_sub.updated()) {
		_battery_valid = _battery_sub.copy(&_battery);
	}

	if (!_lpos_valid || !_att_valid || !_angvel_valid) {
		triggerExit("invalid EKF2 state", true);
		perf_end(_loop_perf);
		return;
	}

	const hrt_abstime now = hrt_absolute_time();
	const float elapsed_s = (now - _mode_enter_us) * 1e-6f;

	// Attitude rotation matrix R_ned_frd
	const matrix::Dcmf R_ned_frd(matrix::Quatf(_att.q));
	const matrix::Dcmf R_frd_ned = R_ned_frd.transpose();
	const float up_z = R_ned_frd(2, 2); // +1.0 when upright in NED/FRD

	// Height-invariant & step-jump-immune AGL
	static constexpr float kNominalTrainHeightM = 1.413f;
	const float cos_tilt = math::max(up_z, 0.25f);
	const float delta_h_inertial = _p0_ned(2) - _lpos.z; // NED: +Z down -> climb gives positive delta_h
	const float agl_est_inertial = _entry_agl_m + delta_h_inertial;
	const float h_n = armor_strike_nn::clampf((kNominalTrainHeightM + delta_h_inertial) / cos_tilt, 0.02f, 5.0f);

	const matrix::Vector3f p_now_ned(_lpos.x, _lpos.y, _lpos.z);
	const matrix::Vector3f v_now_ned(_lpos.vx, _lpos.vy, _lpos.vz);

	// Signed distance in front of target plane along outward horizontal normal (-_fwd_xy_ned)
	const float dn_xy = (p_now_ned - _p_target_ned).dot(-_fwd_xy_ned);
	const float dist_to_target = (_p_target_ned - p_now_ned).norm();
	const float dist_from_start = (p_now_ned - _p0_ned).xy().norm();

	// Safety geofence checks
	if (up_z < 0.423f) {
		triggerExit("tilt > 65 deg", true);
		perf_end(_loop_perf);
		return;
	}

	if (agl_est_inertial < 0.25f || delta_h_inertial < -0.65f) {
		triggerExit("low altitude / excess drop", true);
		perf_end(_loop_perf);
		return;
	}

	if (dist_from_start > 4.0f) {
		triggerExit("geofence > 4.0 m", true);
		perf_end(_loop_perf);
		return;
	}

	if (elapsed_s > 6.0f) {
		triggerExit("timeout > 6.0 s", true);
		perf_end(_loop_perf);
		return;
	}

	// Impact latch: Dry-run virtual plane OR full-rate IMU peak / velocity-reversal backup (near-target gated)
	if (!_hit_latched) {
		if (_param_dry_run.get()) {
			if (dn_xy < 0.05f) {
				_hit_latched = true;
				_hit_time_us = now;
				PX4_INFO("Armor Strike dry-run virtual hit latched at t=%.2fs", (double)elapsed_s);
			}

		} else {
			const float a_imu = _imu_peak_ms2;
			_imu_peak_ms2 = 0.0f;
			const float thresh_ms2 = math::constrain(_param_imu_g.get(), 2.5f, 12.0f) * 9.81f;
			const float v_fwd = v_now_ned.dot(_fwd_xy_ned);

			if (v_fwd > _peak_fwd_vel_mps) {
				_peak_fwd_vel_mps = v_fwd;
			}

			const bool imu_hit = (a_imu > thresh_ms2);
			const bool vel_rev_hit = (_peak_fwd_vel_mps > 1.5f) && (v_fwd < 0.3f) && ((_peak_fwd_vel_mps - v_fwd) > 3.0f);

			if (elapsed_s > 0.03f && dist_to_target < 0.65f && (imu_hit || vel_rev_hit)) {
				_hit_latched = true;
				_hit_time_us = now;
				PX4_INFO("Armor Strike IMU hit latched: peak=%.1fg dv=%.1fm/s t=%.2fs",
					 (double)(a_imu / 9.81f), (double)(_peak_fwd_vel_mps - v_fwd), (double)elapsed_s);

			} else if (dn_xy < -0.30f) {
				triggerExit("miss overshoot > 0.30 m", true);
				perf_end(_loop_perf);
				return;
			}
		}
	}

	// Post-impact automatic handoff back to PX4 once attitude & velocity settle
	if (_hit_latched && _param_ho_en.get()) {
		const float post_hit_s = (now - _hit_time_us) * 1e-6f;
		const float cos_ho_tilt = cosf(math::radians(math::constrain(_param_ho_tilt.get(), 8.0f, 35.0f)));
		const float v_xy = hypotf(_lpos.vx, _lpos.vy);
		const float v_z_abs = fabsf(_lpos.vz);
		const float omega_rp = hypotf(_angvel.xyz[0], _angvel.xyz[1]);

		const bool settled = (up_z >= cos_ho_tilt)
				     && (v_xy <= _param_ho_vxy.get())
				     && (v_z_abs <= 0.8f)
				     && (omega_rp <= 2.5f);

		if (post_hit_s >= _param_ho_min_t.get() && settled) {
			_handoff_ok_cycles++;

		} else {
			_handoff_ok_cycles = 0;
		}

		if (_handoff_ok_cycles >= 15) {
			triggerExit("recovery complete", false);
			perf_end(_loop_perf);
			return;

		} else if (post_hit_s >= _param_ho_max_t.get() && up_z >= 0.85f) {
			triggerExit("post-hit timeout handoff", false);
			perf_end(_loop_perf);
			return;
		}
	}

	// Build FLU body-frame observations matching airgym/envs/task/armor_strike.py
	const matrix::Vector3f g_frd = R_frd_ned * matrix::Vector3f(0.0f, 0.0f, 1.0f);
	const float g_flu[3] = {g_frd(0), -g_frd(1), -g_frd(2)};

	const float omega_flu[3] = {_angvel.xyz[0], -_angvel.xyz[1], -_angvel.xyz[2]};

	const matrix::Vector3f v_frd = R_frd_ned * v_now_ned;
	const float vel_flu[3] = {v_frd(0), -v_frd(1), -v_frd(2)};

	const matrix::Vector3f goal_ned = _hit_latched ? _p_retreat_ned : _p_target_ned;
	const matrix::Vector3f rel_frd = R_frd_ned * (goal_ned - p_now_ned);
	const float p_goal_flu[3] = {
		armor_strike_nn::clampf(rel_frd(0), -6.0f, 6.0f),
		armor_strike_nn::clampf(-rel_frd(1), -6.0f, 6.0f),
		armor_strike_nn::clampf(-rel_frd(2), -6.0f, 6.0f)
	};

	const matrix::Vector3f n_frd = R_frd_ned * _n_target_ned;
	const float n_plate_flu[3] = {n_frd(0), -n_frd(1), -n_frd(2)};

	const float volt = (_battery_valid && _battery.voltage_v > 5.0f) ? _battery.voltage_v : 7.8f;
	const float ocv_n = (volt - 6.5f) / 2.0f;
	const float soc = (_battery_valid && _battery.remaining >= 0.0f && _battery.remaining <= 1.0f) ? _battery.remaining : 0.8f;

	for (size_t s = 0; s + 1 < armor_strike_nn::kHistLen; ++s) {
		memcpy(_hist[s], _hist[s + 1], sizeof(_hist[0]));
	}

	float *cur_h = _hist[armor_strike_nn::kHistLen - 1];
	cur_h[0] = g_flu[0];
	cur_h[1] = g_flu[1];
	cur_h[2] = g_flu[2];
	cur_h[3] = omega_flu[0];
	cur_h[4] = omega_flu[1];
	cur_h[5] = omega_flu[2];
	cur_h[6] = vel_flu[0];
	cur_h[7] = vel_flu[1];
	cur_h[8] = vel_flu[2];
	cur_h[9] = h_n;
	cur_h[10] = _prev_action[0];
	cur_h[11] = _prev_action[1];
	cur_h[12] = _prev_action[2];
	cur_h[13] = _prev_action[3];
	cur_h[14] = ocv_n;
	cur_h[15] = soc;

	float obs[armor_strike_nn::kObsDim];
	memcpy(obs, _hist, armor_strike_nn::kHistDim * sizeof(float));

	float *c = obs + armor_strike_nn::kHistDim;
	c[0] = g_flu[0];
	c[1] = g_flu[1];
	c[2] = g_flu[2];
	c[3] = omega_flu[0];
	c[4] = omega_flu[1];
	c[5] = omega_flu[2];
	c[6] = vel_flu[0];
	c[7] = vel_flu[1];
	c[8] = vel_flu[2];
	c[9] = p_goal_flu[0];
	c[10] = p_goal_flu[1];
	c[11] = p_goal_flu[2];
	c[12] = n_plate_flu[0];
	c[13] = n_plate_flu[1];
	c[14] = n_plate_flu[2];
	c[15] = _param_overhang.get() ? 1.0f : 0.0f;
	c[16] = h_n;
	c[17] = _hit_latched ? 1.0f : 0.0f;
	c[18] = soc;
	c[19] = _prev_action[0];
	c[20] = _prev_action[1];
	c[21] = _prev_action[2];
	c[22] = _prev_action[3];

	float act[armor_strike_nn::kActDim];
	armor_strike_nn::infer(obs, act);
	memcpy(_prev_action, act, sizeof(_prev_action));

	const float thr_hover = resolveHoverThrottle();

	float roll_sp = 0.0f;
	float pitch_sp = 0.0f;
	float yaw_sp = 0.0f;
	float thrust_up = 0.0f;
	armor_strike_nn::action_to_px4_rates_and_thrust(
		act, thr_hover, _param_thr_min.get(), _param_thr_max.get(),
		roll_sp, pitch_sp, yaw_sp, thrust_up);

	const float slew_rate = _param_slew_rate.get();

	if (!_hit_latched && slew_rate > 1.0f) {
		const float max_step = slew_rate * 0.01f; // 100 Hz tick
		roll_sp = _cmd_roll_sp + armor_strike_nn::clampf(roll_sp - _cmd_roll_sp, -max_step, max_step);
		pitch_sp = _cmd_pitch_sp + armor_strike_nn::clampf(pitch_sp - _cmd_pitch_sp, -max_step, max_step);
	}

	_cmd_roll_sp = roll_sp;
	_cmd_pitch_sp = pitch_sp;

	vehicle_rates_setpoint_s sp{};
	sp.timestamp = now;
	sp.roll = roll_sp;
	sp.pitch = pitch_sp;
	sp.yaw = yaw_sp;
	sp.thrust_body[0] = 0.0f;
	sp.thrust_body[1] = 0.0f;
	sp.thrust_body[2] = -thrust_up; // NED/FRD: negative Z is upward thrust
	sp.reset_integral = false;
	_rates_sp_pub.publish(sp);

	perf_end(_loop_perf);
}

int McArmorStrikeNN::task_spawn(int argc, char *argv[])
{
	McArmorStrikeNN *instance = new McArmorStrikeNN();

	if (instance) {
		_object.store(instance);
		_task_id = task_id_is_work_queue;

		if (instance->init()) {
			return PX4_OK;
		}

	} else {
		PX4_ERR("alloc failed");
	}

	delete instance;
	_object.store(nullptr);
	_task_id = -1;
	return PX4_ERROR;
}

int McArmorStrikeNN::print_status()
{
	PX4_INFO("mode_id=%d active=%d hit=%d exit=%d",
		 _mode_id, (int)_mode_active, (int)_hit_latched, (int)_exit_requested);
	perf_print_counter(_loop_perf);
	return 0;
}

int McArmorStrikeNN::custom_command(int argc, char *argv[])
{
	return print_usage("unknown command");
}

int McArmorStrikeNN::print_usage(const char *reason)
{
	if (reason) {
		PX4_WARN("%s\n", reason);
	}

	PRINT_MODULE_DESCRIPTION(
		R"DESCR_STR(
### Description
RMUC 2027 onboard RL ArmorStrike CTBR flight mode ("Armor Strike").
Registers as an external flight mode visible in QGC using rates-only control.
)DESCR_STR");

	PRINT_MODULE_USAGE_NAME("mc_armor_strike_nn", "controller");
	PRINT_MODULE_USAGE_COMMAND("start");
	PRINT_MODULE_USAGE_DEFAULT_COMMANDS();
	return 0;
}

extern "C" __EXPORT int mc_armor_strike_nn_main(int argc, char *argv[])
{
	return McArmorStrikeNN::main(argc, argv);
}
