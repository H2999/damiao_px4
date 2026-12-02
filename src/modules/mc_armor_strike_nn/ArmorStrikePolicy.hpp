/****************************************************************************
 * Standalone zero-allocation C++ inference for RM27 ArmorStrike CTBR policy
 * (151 -> 4). To update the policy after retraining with a new URDF, simply
 * overwrite armor_strike_weights.hpp and rebuild.
 ****************************************************************************/
#pragma once

#include <cmath>
#include <cstddef>

#include "armor_strike_weights.hpp"

namespace armor_strike_nn
{

static constexpr size_t kObsDim = 151;
static constexpr size_t kHistLen = 8;
static constexpr size_t kHistStepDim = 16;
static constexpr size_t kHistDim = 128;
static constexpr size_t kCurrDim = 23;
static constexpr size_t kEstDim = 9;
static constexpr size_t kActDim = 4;

// Stage 38/40/41 action scaling in AirGym FLU frame.
static constexpr float kMaxRateRoll = 4.2f;   // rad/s
static constexpr float kMaxRatePitch = 4.2f;  // rad/s
static constexpr float kMaxRateYaw = 0.8f;    // rad/s
static constexpr float kCtbrThrottleCap = 0.70f;
static constexpr float kNominalHoverCtbr = 1.0f / 3.5f;  // 0.285714 (1g / 3.5g)

inline float clampf(float x, float lo, float hi)
{
	return (x < lo) ? lo : ((x > hi) ? hi : x);
}

inline void linear_relu(const float *x, const float *w, const float *b, float *y, size_t in_dim, size_t out_dim, bool relu)
{
	for (size_t o = 0; o < out_dim; ++o) {
		float acc = b[o];
		const float *row = w + o * in_dim;

		for (size_t i = 0; i < in_dim; ++i) {
			acc += row[i] * x[i];
		}

		y[o] = (relu && acc < 0.0f) ? 0.0f : acc;
	}
}

/**
 * Forward pass matching scripts/export_armor_strike.py TorchScript actor:
 *   obs_norm = clamp((obs - obs_mean) * obs_inv_std, -5, 5)  [no clamp in export: verify!]
 *   est = MLP(obs_norm[0:128], 128 -> 96 -> 48 -> 9, ReLU)
 *   act = clamp(MLP(concat(obs_norm[128:151], est), 32 -> 96 -> 48 -> 4, ReLU), -1, 1)
 */
inline void infer(const float obs[kObsDim], float act_out[kActDim])
{
	float x[kObsDim];

	for (size_t i = 0; i < kObsDim; ++i) {
		x[i] = clampf((obs[i] - obs_mean[i]) * obs_inv_std[i], -5.0f, 5.0f);
	}

	float h1[96];
	float h2[48];
	float est[kEstDim];

	linear_relu(x, est_0_weight, est_0_bias, h1, kHistDim, 96, true);
	linear_relu(h1, est_1_weight, est_1_bias, h2, 96, 48, true);
	linear_relu(h2, est_2_weight, est_2_bias, est, 48, kEstDim, false);

	float act_in[kCurrDim + kEstDim];

	for (size_t i = 0; i < kCurrDim; ++i) {
		act_in[i] = x[kHistDim + i];
	}

	for (size_t i = 0; i < kEstDim; ++i) {
		act_in[kCurrDim + i] = est[i];
	}

	float a1[96];
	float a2[48];
	float mu[kActDim];

	linear_relu(act_in, act_0_weight, act_0_bias, a1, kCurrDim + kEstDim, 96, true);
	linear_relu(a1, act_1_weight, act_1_bias, a2, 96, 48, true);
	linear_relu(a2, mu_weight, mu_bias, mu, 48, kActDim, false);

	for (size_t i = 0; i < kActDim; ++i) {
		act_out[i] = clampf(mu[i], -1.0f, 1.0f);
	}
}

/**
 * Convert normalized AirGym FLU policy action [-1, 1]^4 into PX4 FRD
 * VehicleRatesSetpoint (roll/pitch/yaw rad/s, upward thrust in [min_thr, max_thr]).
 */
inline void action_to_px4_rates_and_thrust(
	const float act[kActDim],
	float hover_thr_px4,
	float min_thr_px4,
	float max_thr_px4,
	float &roll_rate_frd,
	float &pitch_rate_frd,
	float &yaw_rate_frd,
	float &thrust_up_px4)
{
	// AirGym FLU -> PX4 FRD: X unchanged, Y & Z negated.
	roll_rate_frd = kMaxRateRoll * clampf(act[0], -1.0f, 1.0f);
	pitch_rate_frd = -kMaxRatePitch * clampf(act[1], -1.0f, 1.0f);
	yaw_rate_frd = -kMaxRateYaw * clampf(act[2], -1.0f, 1.0f);

	const float ctbr_thr = clampf(0.5f * (clampf(act[3], -1.0f, 1.0f) + 1.0f), 0.0f, kCtbrThrottleCap);
	const float scale = (hover_thr_px4 > 0.05f) ? (hover_thr_px4 / kNominalHoverCtbr) : 1.0f;
	const float hi = clampf(max_thr_px4, 0.25f, 0.90f);
	const float lo = clampf(min_thr_px4, 0.0f, hi - 0.05f);
	thrust_up_px4 = clampf(ctbr_thr * scale, lo, hi);
}

} // namespace armor_strike_nn
