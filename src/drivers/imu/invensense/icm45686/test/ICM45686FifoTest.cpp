// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 PX4 Development Team. All rights reserved.

#include "../ICM45686_fifo.hpp"

#include <cstdio>
#include <cstdlib>

using namespace InvenSense_ICM45686;

static int failures = 0;
#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); ++failures; } } while (false)

struct Report {
	uint8_t samples{0};
	int16_t x[32] {};
	int16_t y[32] {};
	int16_t z[32] {};
};

// Construct wire bytes, not already-decoded integer samples. FIFO words are LE.
static FIFO::DATA packet(int32_t accel, int32_t gyro = 0)
{
	FIFO::DATA f{};
	const uint32_t a = uint32_t(accel) & 0xfffff;
	const uint32_t g = uint32_t(gyro) & 0xfffff;
	f.ACCEL_DATA_XH = f.ACCEL_DATA_YH = f.ACCEL_DATA_ZH = (a >> 4) & 0xff;
	f.ACCEL_DATA_XL = f.ACCEL_DATA_YL = f.ACCEL_DATA_ZL = (a >> 12) & 0xff;
	f.GYRO_DATA_XH = f.GYRO_DATA_YH = f.GYRO_DATA_ZH = (g >> 4) & 0xff;
	f.GYRO_DATA_XL = f.GYRO_DATA_YL = f.GYRO_DATA_ZL = (g >> 12) & 0xff;
	f.HIGHRES_X_LSB = f.HIGHRES_Y_LSB = f.HIGHRES_Z_LSB = ((a & 0xf) << 4) | (g & 0xf);
	return f;
}

static void test_wire_format()
{
	FIFO::DATA f{};
	f.ACCEL_DATA_XL = 0x12;
	f.ACCEL_DATA_XH = 0x34;
	f.GYRO_DATA_XL = 0xfe;
	f.GYRO_DATA_XH = 0xdc;
	f.HIGHRES_X_LSB = 0xa5;
	f.ACCEL_DATA_YL = 0x23;
	f.ACCEL_DATA_YH = 0x45;
	f.GYRO_DATA_YL = 0x80;
	f.HIGHRES_Y_LSB = 0x6b;
	f.ACCEL_DATA_ZL = 0xff;
	f.HIGHRES_Z_LSB = 0x07;
	CHECK(FIFO::decode_accel(f).x == 0x1234a);
	CHECK(FIFO::decode_gyro(f).x == -4667); // signed 0xfedc5
	CHECK(FIFO::decode_accel(f).y == 0x23456);
	CHECK(FIFO::decode_gyro(f).y == -524277);
	CHECK(FIFO::decode_accel(f).z == -4096);
	CHECK(FIFO::decode_gyro(f).z == 7);

	// Changing gyro extension bits must not change the acceleration.
	for (uint8_t nibble = 0; nibble < 16; ++nibble) {
		f.HIGHRES_X_LSB = 0xa0 | nibble;
		CHECK(FIFO::decode_accel(f).x == 0x1234a);
	}

	CHECK(FIFO::decode_20bit(0x7f, 0xff, 0x0f) == 524287);
	CHECK(FIFO::decode_20bit(0x80, 0, 0) == -524288);
	CHECK(FIFO::decode_20bit(0xff, 0xff, 0x0f) == -1);
}

static void test_one_g_and_large_signal()
{
	Report out{};
	FIFO::DATA f[] {packet(16384, 131), packet(-16384, -131)};
	CHECK(!FIFO::decode_batch(f, 2, out, FIFO::decode_accel, 2));
	CHECK(out.samples == 2 && out.x[0] == 8192 && out.z[1] == -8192);
	CHECK(!FIFO::decode_batch(f, 2, out, FIFO::decode_gyro, 1));
	CHECK(out.samples == 2 && out.y[0] == 131 && out.z[1] == -131);

	FIFO::DATA large[] {packet(131072, 262144), packet(-131072, -262144)};
	CHECK(FIFO::decode_batch(large, 2, out, FIFO::decode_accel, 2));
	CHECK(out.samples == 2 && out.x[0] == 8192 && out.z[1] == -8192);
	CHECK(FIFO::decode_batch(large, 2, out, FIFO::decode_gyro, 1));
	CHECK(out.samples == 2 && out.x[0] == 16384 && out.z[1] == -16384);
}

static void test_invalid_samples()
{
	// The sentinel in one axis invalidates the whole vector, independently of
	// the OTHER sensor's low nibble. Exercise first/middle/last positions.
	Report out{};

	for (unsigned bad_index = 0; bad_index < 3; ++bad_index) {
		FIFO::DATA f[] {packet(131072, 131072), packet(65536, 65536), packet(-131072, -131072)};
		f[bad_index].ACCEL_DATA_YL = 0x80;
		f[bad_index].ACCEL_DATA_YH = 0;
		f[bad_index].HIGHRES_Y_LSB = 0x0f;
		CHECK(!FIFO::decode_accel(f[bad_index]).valid());
		CHECK(FIFO::decode_batch(f, 3, out, FIFO::decode_accel, 2));
		CHECK(out.samples == 2);
		unsigned j = 0;

		for (unsigned i = 0; i < 3; ++i) {
			if (i != bad_index) {
				const int16_t expected[] {8192, 4096, -8192};
				CHECK(out.x[j] == expected[i] && out.y[j] == expected[i] && out.z[j] == expected[i]);
				++j;
			}
		}
	}

	FIFO::DATA f[] {packet(0, -524288), packet(-524288, 0)};
	CHECK(!FIFO::decode_gyro(f[0]).valid());
	CHECK(!FIFO::decode_accel(f[1]).valid());
	CHECK(!FIFO::decode_batch(f, 1, out, FIFO::decode_gyro, 1));
	CHECK(out.samples == 0);
	CHECK(!FIFO::decode_batch(f + 1, 1, out, FIFO::decode_accel, 2));
	CHECK(out.samples == 0);
}

static void test_range_transition()
{
	Report out{};
	FIFO::DATA large[] {packet(262144, 262144)};
	FIFO::DATA quiet[] {packet(16384, 131)};
	bool accel_scaled = FIFO::decode_batch(large, 1, out, FIFO::decode_accel, 2);
	CHECK(accel_scaled && out.x[0] == 16384);
	const int16_t previous = out.x[0];
	accel_scaled = FIFO::decode_batch(quiet, 1, out, FIFO::decode_accel, 2, accel_scaled);
	CHECK(accel_scaled && out.x[0] == 1024); // 1 g remains 1 g at the retained larger scale
	// One-sample trapezoidal integration must average 16 g and 1 g to 8.5 g.
	// Restoring the old fine scale would rescale previous to 131072, which
	// cannot fit in the int16 history of PX4Accelerometer::set_scale().
	CHECK((int32_t(previous) + out.x[0]) * 8 / 2 == 69632);
	bool gyro_scaled = FIFO::decode_batch(large, 1, out, FIFO::decode_gyro, 1);
	CHECK(gyro_scaled);
	gyro_scaled = FIFO::decode_batch(quiet, 1, out, FIFO::decode_gyro, 1, gyro_scaled);
	CHECK(gyro_scaled && out.x[0] == 8);
}

int main()
{
	test_wire_format();
	test_one_g_and_large_signal();
	test_invalid_samples();
	test_range_transition();
	std::printf("ICM45686 FIFO regression tests: %s\n", failures ? "FAILED" : "PASSED");
	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
