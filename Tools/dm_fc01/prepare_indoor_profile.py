#!/usr/bin/env python3
"""Create reviewable QGC parameter/rollback files from a DM-FC01 ULog.

Offline only: never opens a serial port, sends commands, or modifies a ULog.
This is an isolation/diagnostic profile, not a flight acceptance certificate.
"""

import argparse
import hashlib
import json
from pathlib import Path


EXPECTED_IDS = {
    "CAL_ACC0_ID": 6946826,  # BMI088 accelerometer
    "CAL_GYRO0_ID": 6684682,  # BMI088 gyroscope
    "CAL_ACC1_ID": 3407906,  # ICM45686
    "CAL_GYRO1_ID": 3407906,
}


def make_changes(parameters):
    for key, expected in EXPECTED_IDS.items():
        if parameters.get(key) != expected:
            raise ValueError(f"{key}: expected {expected}, got {parameters.get(key)}; refusing profile")
    if parameters.get("CAL_ACC0_PRIO", 0) <= 0 or parameters.get("CAL_GYRO0_PRIO", 0) <= 0:
        raise ValueError("BMI088 must already be calibrated and enabled")
    if parameters.get("RC_MAP_FLTMODE") != 7 or parameters.get("RC_MAP_KILL_SW") != 8:
        raise ValueError("Expected installed CH7 mode / CH8 kill mapping")
    if parameters.get("COM_FLTMODE4") not in (2, 9, 10):
        raise ValueError("Slot 4 must be Takeoff, Position or Position Slow; inspect switch mapping first")
    if parameters.get("MC_SLOW_MAP_HVEL") != 0 or parameters.get("MC_SLOW_MAP_VVEL") != 0:
        raise ValueError("Slow-mode AUX velocity limits are mapped; inspect them before using default limits")

    changes = {
        # Use standard sensor voting with the suspect sensor excluded. Merely
        # increasing BMI088 priority does not lock a multi-EKF selector to it.
        "SENS_IMU_MODE": 1,
        "EKF2_MULTI_IMU": 0,
        "CAL_ACC1_PRIO": 0,
        "CAL_GYRO1_PRIO": 0,
        # Retain all enabled profiles and add sensor comparison + raw vision.
        "SDLOG_PROFILE": int(parameters["SDLOG_PROFILE"]) | (1 << 6) | (1 << 7),
        # Position can operate on local XY. Automatic Takeoff -> Hold cannot
        # complete normally without a valid global reference in this baseline.
        "COM_FLTMODE4": 9,
        # Bound pilot-requested motion during commissioning, without PID tuning.
        # Standard Position has a documented 3 m/s minimum. Use the existing
        # Position Slow task for 1 m/s rather than overriding parameter bounds.
        "MPC_VEL_MANUAL": 3.0,
        "MPC_Z_VEL_MAX_UP": 0.5,
        "MPC_Z_VEL_MAX_DN": 0.5,
        "MC_SLOW_DEF_HVEL": 1.0,
        "MC_SLOW_DEF_VVEL": 0.4,
    }
    for key in changes:
        if key not in parameters:
            raise ValueError(f"Missing parameter: {key}")
    return changes


def qgc_text(parameters, values):
    lines = ["# QGC parameter file. Review changes, import while disarmed, then reboot."]
    for key, value in values.items():
        # Use the type of the logged parameter, not the type of the proposed value.
        integer = isinstance(parameters[key], int)
        formatted = str(int(value)) if integer else format(float(value), ".9g")
        lines.append(f"1\t1\t{key}\t{formatted}\t{6 if integer else 9}")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ulog", type=Path)
    parser.add_argument("output", type=Path, help="New directory; existing files are never overwritten")
    args = parser.parse_args()
    from pyulog import ULog

    ulog = ULog(str(args.ulog))
    if ulog.msg_info_dict.get("ver_hw") != "DAMIAO_DM_FC01":
        raise ValueError("Not a DAMIAO_DM_FC01 log")
    parameters = dict(ulog.initial_parameters)
    for _, key, value in ulog.changed_parameters:
        parameters[key] = value
    changes = make_changes(parameters)
    rollback = {key: parameters[key] for key in changes}
    args.output.mkdir(parents=True, exist_ok=False)
    (args.output / "apply.params").write_text(qgc_text(parameters, changes))
    (args.output / "rollback.params").write_text(qgc_text(parameters, rollback))
    manifest = {
        "source_log": str(args.ulog.resolve()),
        "source_sha256": hashlib.sha256(args.ulog.read_bytes()).hexdigest(),
        "hardware": ulog.msg_info_dict["ver_hw"],
        "changes": {key: {"before": rollback[key], "after": value} for key, value in changes.items()},
        "limits": [
            "No device was contacted; these files have NOT been applied.",
            "Log snapshot may differ from current parameters; compare with a fresh export before importing.",
            "Disabling ICM45686 removes IMU redundancy; this isolates a fault, it does not repair that sensor.",
            "Raw vision direction, confidence, latency and motor response still need ground verification.",
        ],
    }
    (args.output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(json.dumps(manifest, indent=2))


if __name__ == "__main__":
    main()
