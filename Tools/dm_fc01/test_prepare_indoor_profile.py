import unittest

from prepare_indoor_profile import EXPECTED_IDS, make_changes, qgc_text


class ProfileSafetyTest(unittest.TestCase):
    def setUp(self):
        self.parameters = dict(EXPECTED_IDS, CAL_ACC0_PRIO=75, CAL_GYRO0_PRIO=75,
                               RC_MAP_FLTMODE=7, RC_MAP_KILL_SW=8, COM_FLTMODE4=10,
                               SENS_IMU_MODE=0, EKF2_MULTI_IMU=3, CAL_ACC1_PRIO=25,
                               CAL_GYRO1_PRIO=25, SDLOG_PROFILE=17, MPC_VEL_MANUAL=10.0,
                               MPC_Z_VEL_MAX_UP=3.0, MPC_Z_VEL_MAX_DN=1.5,
                               MC_SLOW_DEF_HVEL=3.0, MC_SLOW_DEF_VVEL=1.0,
                               MC_SLOW_MAP_HVEL=0, MC_SLOW_MAP_VVEL=0)

    def test_reordered_sensor_slots_are_refused(self):
        self.parameters["CAL_ACC0_ID"] = 3407906
        with self.assertRaises(ValueError):
            make_changes(self.parameters)

    def test_disabled_primary_is_refused(self):
        self.parameters["CAL_GYRO0_PRIO"] = 0
        with self.assertRaises(ValueError):
            make_changes(self.parameters)

    def test_unknown_switch_assignment_is_refused(self):
        self.parameters["COM_FLTMODE4"] = 7
        with self.assertRaises(ValueError):
            make_changes(self.parameters)

    def test_aux_velocity_override_is_refused(self):
        self.parameters["MC_SLOW_MAP_HVEL"] = 1
        with self.assertRaises(ValueError):
            make_changes(self.parameters)

    def test_logging_bits_preserve_previous_profiles(self):
        self.parameters["SDLOG_PROFILE"] = 19
        result = make_changes(self.parameters)
        self.assertEqual(result["SDLOG_PROFILE"], 211)

    def test_profile_and_rollback_roundtrip_types_and_values(self):
        changes = make_changes(self.parameters)
        for values in (changes, {key: self.parameters[key] for key in changes}):
            lines = qgc_text(self.parameters, values).splitlines()[1:]
            for line in lines:
                _, _, key, value, kind = line.split("\t")
                self.assertAlmostEqual(float(value), values[key])
                self.assertEqual(int(kind), 6 if isinstance(self.parameters[key], int) else 9)
        # Do not conceal a poor VIO estimate or modify calibration / motor control.
        self.assertNotIn("EKF2_EV_NOISE_MD", changes)
        self.assertNotIn("MPC_THR_HOVER", changes)
        self.assertFalse(any("OFF" in key or "SCALE" in key for key in changes))


if __name__ == "__main__":
    unittest.main()
