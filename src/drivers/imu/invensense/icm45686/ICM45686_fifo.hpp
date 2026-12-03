// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 PX4 Development Team. All rights reserved.

#pragma once

#include "InvenSense_ICM45686_registers.hpp"

namespace InvenSense_ICM45686
{
namespace FIFO
{

// FIFO is little endian by default. The extension byte contains accel in
// bits [7:4] and gyro in bits [3:0] (DS-000577, high-resolution FIFO format).
constexpr int32_t decode_20bit(uint8_t msb, uint8_t lsb, uint8_t extension)
{
	const uint32_t value = (uint32_t(msb) << 12) | (uint32_t(lsb) << 4) | (extension & 0x0f);
	return (value & 0x80000) ? int32_t(value) - 0x100000 : int32_t(value);
}

struct RawSample {
	int32_t x;
	int32_t y;
	int32_t z;

	constexpr bool valid() const
	{
		return x != -524288 && y != -524288 && z != -524288;
	}
};

constexpr RawSample decode_accel(const DATA &sample)
{
	return {
		decode_20bit(sample.ACCEL_DATA_XL, sample.ACCEL_DATA_XH, sample.HIGHRES_X_LSB >> 4),
		decode_20bit(sample.ACCEL_DATA_YL, sample.ACCEL_DATA_YH, sample.HIGHRES_Y_LSB >> 4),
		decode_20bit(sample.ACCEL_DATA_ZL, sample.ACCEL_DATA_ZH, sample.HIGHRES_Z_LSB >> 4)
	};
}

constexpr RawSample decode_gyro(const DATA &sample)
{
	return {
		decode_20bit(sample.GYRO_DATA_XL, sample.GYRO_DATA_XH, sample.HIGHRES_X_LSB),
		decode_20bit(sample.GYRO_DATA_YL, sample.GYRO_DATA_YH, sample.HIGHRES_Y_LSB),
		decode_20bit(sample.GYRO_DATA_ZL, sample.GYRO_DATA_ZH, sample.HIGHRES_Z_LSB)
	};
}

// Select one scale for the entire batch before narrowing to int16_t. Leave
// headroom for the subsequent sensor rotation (less than INT16_MAX / sqrt(2)).
// Invalid samples must stay excluded in both the high- and low-range paths.
template<typename Report, typename Decoder>
bool decode_batch(const DATA fifo[], uint8_t samples, Report &report, Decoder decode, int32_t resolution_divisor,
		  bool force_scaled = false)
{
	constexpr int32_t limit = 23000;
	bool scaled = force_scaled;

	for (uint8_t i = 0; i < samples; ++i) {
		const RawSample value = decode(fifo[i]);

		if (value.valid()) {
			scaled |= value.x / resolution_divisor > limit || value.x / resolution_divisor < -limit
				  || value.y / resolution_divisor > limit || value.y / resolution_divisor < -limit
				  || value.z / resolution_divisor > limit || value.z / resolution_divisor < -limit;
		}
	}

	const int32_t divisor = scaled ? 16 : resolution_divisor;
	report.samples = 0;

	for (uint8_t i = 0; i < samples; ++i) {
		const RawSample value = decode(fifo[i]);

		if (value.valid()) {
			report.x[report.samples] = value.x / divisor;
			report.y[report.samples] = value.y / divisor;
			report.z[report.samples] = value.z / divisor;
			++report.samples;
		}
	}

	return scaled;
}

} // namespace FIFO
} // namespace InvenSense_ICM45686
