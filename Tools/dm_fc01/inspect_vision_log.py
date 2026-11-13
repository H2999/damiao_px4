#!/usr/bin/env python3
"""Offline vision/IMU evidence summary. Never authorizes flight or opens hardware."""

import argparse
import json
from pathlib import Path

import numpy as np
from pyulog import ULog


def stats(values):
    values = np.asarray(values)
    values = values[np.isfinite(values)]
    return None if not len(values) else dict(zip(
        ("min", "median", "max"), map(float, np.percentile(values, [0, 50, 100]))))


def inspect(path):
    ulog = ULog(str(path))
    datasets = {(item.name, item.multi_id): item.data for item in ulog.data_list}
    report = {"log": str(path), "flight_clearance": "NOT_ASSESSED", "warnings": []}
    selector = datasets.get(("estimator_selector_status", 0))
    if selector is not None:
        changes = np.r_[True, np.diff(selector["primary_instance"]) != 0]
        report["primary_instances"] = [
            {"seconds": (int(t) - ulog.start_timestamp) / 1e6, "instance": int(i)}
            for t, i in zip(selector["timestamp"][changes], selector["primary_instance"][changes])]
    report["ev_position_aids"] = {}
    for (name, instance), data in datasets.items():
        if name == "estimator_aid_src_ev_pos":
            report["ev_position_aids"][instance] = {
                "variance_x_m2": stats(data["observation_variance[0]"]),
                "variance_y_m2": stats(data["observation_variance[1]"]),
                "note": "Aid topics are logged at reduced rate; this is NOT the incoming VIO message rate.",
            }
    raw = datasets.get(("vehicle_visual_odometry", 0))
    if raw is None:
        report["warnings"].append("RAW_VISION_MISSING: enable SDLOG_PROFILE bit 7; cannot verify input rate, resets, quality or frame consistency")
    else:
        dt = np.diff(raw["timestamp"].astype(np.int64)) / 1e6
        report["raw_vision"] = {
            "logged_samples": len(raw["timestamp"]),
            "logged_interval_seconds": stats(dt),
            "position_frames": np.unique(raw["pose_frame"]).astype(int).tolist(),
            "velocity_frames": np.unique(raw["velocity_frame"]).astype(int).tolist(),
            "quality": stats(raw["quality"]),
            "reset_changes": int(np.count_nonzero(np.diff(raw["reset_counter"]))),
            "position_variance_x_m2": stats(raw["position_variance[0]"]),
            "position_variance_y_m2": stats(raw["position_variance[1]"]),
            "sample_age_ms": stats((raw["timestamp"].astype(np.int64) - raw["timestamp_sample"].astype(np.int64)) / 1000),
        }
        if len(dt) and np.max(dt) > 0.2:
            report["warnings"].append("RAW_VISION_LOG_GAPS: check logger dropouts and transport; gap alone does not identify which failed")
        report["warnings"].append("Coordinate direction and scale require a measured ground movement; stationary data alone cannot establish them")
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="+", type=Path)
    args = parser.parse_args()
    print(json.dumps([inspect(path) for path in args.logs], ensure_ascii=False, indent=2))
