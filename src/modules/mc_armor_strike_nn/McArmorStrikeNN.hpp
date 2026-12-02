/****************************************************************************
 * @file McArmorStrikeNN.hpp
 * PX4 (v1.17) onboard RL ArmorStrike CTBR flight mode ("Armor Strike")
 * for RMUC 2027 (DM-FC01 + RATE 1202.5 + 200 g).
 ****************************************************************************/
#pragma once

#include <px4_platform_common/px4_config.h>
#include <px4_platform_common/defines.h>
#include <px4_platform_common/log.h>
#include <px4_platform_common/module.h>
#include <px4_platform_common/module_params.h>
#include <px4_platform_common/px4_work_queue/ScheduledWorkItem.hpp>
#include <perf/perf_counter.h>
#include <matrix/matrix/math.hpp>

#include <uORB/Publication.hpp>
#include <uORB/Subscription.hpp>
#include <uORB/SubscriptionCallback.hpp>
#include <uORB/topics/arming_check_reply.h>
#include <uORB/topics/arming_check_request.h>
#include <uORB/topics/battery_status.h>
#include <uORB/topics/hover_thrust_estimate.h>
#include <uORB/topics/parameter_update.h>
#include <uORB/topics/register_ext_component_reply.h>
#include <uORB/topics/register_ext_component_request.h>
#include <uORB/topics/sensor_combined.h>
#include <uORB/topics/unregister_ext_component.h>
#include <uORB/topics/vehicle_angular_velocity.h>
#include <uORB/topics/vehicle_attitude.h>
#include <uORB/topics/vehicle_command.h>
#include <uORB/topics/vehicle_control_mode.h>
#include <uORB/topics/vehicle_local_position.h>
#include <uORB/topics/vehicle_rates_setpoint.h>
#include <uORB/topics/vehicle_status.h>

#include "ArmorStrikePolicy.hpp"

using namespace time_literals;

class McArmorStrikeNN : public ModuleBase<McArmorStrikeNN>, public ModuleParams, public px4::ScheduledWorkItem
{
public:
	McArmorStrikeNN();
	~McArmorStrikeNN() override;

	static int task_spawn(int argc, char *argv[]);
	static int custom_command(int argc, char *argv[]);
	static int print_usage(const char *reason = nullptr);
	int print_status() override;

	bool init();

private:
	void Run() override;

	void registerMode();
	void unregisterMode();
	void checkModeRegistration();
	void configureRatesSetpoint();
	void replyToArmingCheck(int8_t request_id);
	void onModeEnter();
	void onModeExit();
	void triggerExit(const char *reason, bool is_failsafe);
	void sendModeCommand(uint8_t main_mode, uint8_t sub_mode);
	void publishSafeLevelHover(hrt_abstime now);
	float resolveHoverThrottle() const;

	struct ExitModeTarget {
		uint8_t main_mode{0};
		uint8_t sub_mode{0};
		const char *name{""};
	};

	// Mode registration state
	static constexpr uint64_t kModeRequestId = 0x41534E4EULL; // "ASNN"
	static constexpr uint8_t kMaxExitChain = 6;
	bool _sent_mode_registration{false};
	int8_t _mode_id{-1};
	int8_t _arming_check_id{-1};
	bool _mode_active{false};
	bool _imu_cb_registered{false};
	bool _exit_requested{false};
	uint8_t _prev_nav_state{vehicle_status_s::NAVIGATION_STATE_POSCTL};
	ExitModeTarget _exit_chain[kMaxExitChain] {};
	uint8_t _exit_chain_len{0};
	uint8_t _exit_chain_idx{0};
	hrt_abstime _last_exit_cmd_us{0};

	// Episode / locked target state (NED frame)
	hrt_abstime _last_policy_us{0};
	hrt_abstime _mode_enter_us{0};
	hrt_abstime _hit_time_us{0};
	uint16_t _handoff_ok_cycles{0};
	float _imu_peak_ms2{0.0f};
	float _peak_fwd_vel_mps{0.0f};
	float _cmd_roll_sp{0.0f};
	float _cmd_pitch_sp{0.0f};
	matrix::Vector3f _p0_ned{};
	matrix::Vector3f _fwd_xy_ned{1.0f, 0.0f, 0.0f};
	matrix::Vector3f _p_target_ned{};
	matrix::Vector3f _p_retreat_ned{};
	matrix::Vector3f _n_target_ned{-1.0f, 0.0f, 0.0f};
	float _entry_agl_m{1.413f};
	float _entry_hover_thr{armor_strike_nn::kNominalHoverCtbr};
	bool _hit_latched{false};

	// 8-step x 16-dim history ring buffer + previous normalized action
	float _hist[armor_strike_nn::kHistLen][armor_strike_nn::kHistStepDim] {};
	float _prev_action[armor_strike_nn::kActDim] {};

	// Latest sensor snapshots
	vehicle_local_position_s _lpos{};
	vehicle_attitude_s _att{};
	vehicle_angular_velocity_s _angvel{};
	sensor_combined_s _sensor_combined{};
	battery_status_s _battery{};
	bool _lpos_valid{false};
	bool _att_valid{false};
	bool _angvel_valid{false};
	bool _battery_valid{false};

	perf_counter_t _loop_perf{nullptr};

	// Subscriptions
	uORB::Subscription _vehicle_status_sub{ORB_ID(vehicle_status)};
	uORB::Subscription _parameter_update_sub{ORB_ID(parameter_update)};
	uORB::Subscription _register_ext_component_reply_sub{ORB_ID(register_ext_component_reply)};
	uORB::Subscription _arming_check_request_sub{ORB_ID(arming_check_request)};
	uORB::Subscription _lpos_sub{ORB_ID(vehicle_local_position)};
	uORB::Subscription _att_sub{ORB_ID(vehicle_attitude)};
	uORB::Subscription _angvel_sub{ORB_ID(vehicle_angular_velocity)};
	uORB::SubscriptionCallbackWorkItem _sensor_combined_sub{this, ORB_ID(sensor_combined)};
	uORB::Subscription _battery_sub{ORB_ID(battery_status)};
	uORB::Subscription _hte_sub{ORB_ID(hover_thrust_estimate)};

	// Publications
	uORB::Publication<register_ext_component_request_s> _register_ext_component_request_pub{ORB_ID(register_ext_component_request)};
	uORB::Publication<unregister_ext_component_s> _unregister_ext_component_pub{ORB_ID(unregister_ext_component)};
	uORB::Publication<vehicle_control_mode_s> _config_control_setpoints_pub{ORB_ID(config_control_setpoints)};
	uORB::Publication<arming_check_reply_s> _arming_check_reply_pub{ORB_ID(arming_check_reply)};
	uORB::Publication<vehicle_rates_setpoint_s> _rates_sp_pub{ORB_ID(vehicle_rates_setpoint)};
	uORB::Publication<vehicle_command_s> _vehicle_command_pub{ORB_ID(vehicle_command)};

	param_t _param_mpc_thr_hover{PARAM_INVALID};

	DEFINE_PARAMETERS(
		(ParamBool<px4::params::ASNN_EN>) _param_en,
		(ParamBool<px4::params::ASNN_DRY_RUN>) _param_dry_run,
		(ParamFloat<px4::params::ASNN_VIRT_DIST>) _param_virt_dist,
		(ParamFloat<px4::params::ASNN_VIRT_LAT>) _param_virt_lat,
		(ParamBool<px4::params::ASNN_OVERHANG>) _param_overhang,
		(ParamFloat<px4::params::ASNN_THR_HOVER>) _param_thr_hover,
		(ParamFloat<px4::params::ASNN_THR_MIN>) _param_thr_min,
		(ParamFloat<px4::params::ASNN_THR_MAX>) _param_thr_max,
		(ParamFloat<px4::params::ASNN_SLEW_RATE>) _param_slew_rate,
		(ParamFloat<px4::params::ASNN_IMU_G>) _param_imu_g,
		(ParamBool<px4::params::ASNN_HO_EN>) _param_ho_en,
		(ParamFloat<px4::params::ASNN_HO_MIN_T>) _param_ho_min_t,
		(ParamFloat<px4::params::ASNN_HO_MAX_T>) _param_ho_max_t,
		(ParamFloat<px4::params::ASNN_HO_TILT>) _param_ho_tilt,
		(ParamFloat<px4::params::ASNN_HO_VXY>) _param_ho_vxy,
		(ParamInt<px4::params::ASNN_EXIT_MODE>) _param_exit_mode
	)
};
