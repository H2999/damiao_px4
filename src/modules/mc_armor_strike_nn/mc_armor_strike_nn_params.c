/****************************************************************************
 * @file mc_armor_strike_nn_params.c
 * Parameters for RMUC 2027 onboard RL ArmorStrike CTBR flight mode.
 * Tuned defaults for DM-FC01 + RATE 1202.5 (GF2023) + 200 g airframe.
 ****************************************************************************/

/**
 * Enable Armor Strike NN flight mode on boot
 *
 * @boolean
 * @reboot_required true
 * @group Armor Strike NN
 */
PARAM_DEFINE_INT32(ASNN_EN, 1);

/**
 * Virtual air-impact dry-run mode (no physical wall required)
 *
 * When 1, latches hit automatically when reaching within 5 cm of the virtual
 * target plane. When 0, uses full-rate IMU acceleration spike (or velocity
 * reversal backup) for real physical impact detection.
 *
 * @boolean
 * @group Armor Strike NN
 */
PARAM_DEFINE_INT32(ASNN_DRY_RUN, 1);

/**
 * Virtual target distance ahead of nose on mode entry
 *
 * Set ~0.25 m deeper than actual hover distance (e.g. 2.25 m when hovering
 * 2.0 m from target) so sprint stays active until impact.
 *
 * @unit m
 * @min 1.0
 * @max 4.0
 * @group Armor Strike NN
 */
PARAM_DEFINE_FLOAT(ASNN_VIRT_DIST, 2.25f);

/**
 * Virtual target lateral offset (right positive in FRD)
 *
 * @unit m
 * @min -0.6
 * @max 0.6
 * @group Armor Strike NN
 */
PARAM_DEFINE_FLOAT(ASNN_VIRT_LAT, 0.0f);

/**
 * Target overhang flag (1=Outpost 75 deg, 0=Base 90 deg)
 *
 * @boolean
 * @group Armor Strike NN
 */
PARAM_DEFINE_INT32(ASNN_OVERHANG, 1);

/**
 * Calibrated hover throttle override (0 = auto-use live HTE or MPC_THR_HOVER)
 *
 * @min 0.0
 * @max 0.8
 * @group Armor Strike NN
 */
PARAM_DEFINE_FLOAT(ASNN_THR_HOVER, 0.0f);

/**
 * Minimum commanded collective thrust in flight
 *
 * Prevents zero-throttle commands that drive 2S micro motors onto DShot idle
 * during aggressive rate transitions.
 *
 * @min 0.0
 * @max 0.30
 * @group Armor Strike NN
 */
PARAM_DEFINE_FLOAT(ASNN_THR_MIN, 0.15f);

/**
 * Hard upper ceiling on commanded collective thrust
 *
 * @min 0.25
 * @max 0.90
 * @group Armor Strike NN
 */
PARAM_DEFINE_FLOAT(ASNN_THR_MAX, 0.88f);

/**
 * Pre-hit roll/pitch rate setpoint slew limit (0 disables; bypassed after impact)
 *
 * Smooths initial launch pitch/roll step to avoid pre-hit 0/1 motor saturation
 * while keeping full torque authority after impact latch.
 *
 * @unit rad/s^2
 * @min 0.0
 * @max 200.0
 * @group Armor Strike NN
 */
PARAM_DEFINE_FLOAT(ASNN_SLEW_RATE, 40.0f);

/**
 * Specific-force impact detection threshold in g (ASNN_DRY_RUN=0)
 *
 * @min 2.5
 * @max 12.0
 * @group Armor Strike NN
 */
PARAM_DEFINE_FLOAT(ASNN_IMU_G, 5.5f);

/**
 * Enable automatic handoff to PX4 after post-impact RL attitude recovery
 *
 * @boolean
 * @group Armor Strike NN
 */
PARAM_DEFINE_INT32(ASNN_HO_EN, 1);

/**
 * Minimum RL post-impact recovery time before handoff
 *
 * @unit s
 * @min 0.20
 * @max 2.00
 * @group Armor Strike NN
 */
PARAM_DEFINE_FLOAT(ASNN_HO_MIN_T, 0.60f);

/**
 * Maximum RL post-impact recovery time before forced handoff when upright
 *
 * @unit s
 * @min 0.80
 * @max 5.00
 * @group Armor Strike NN
 */
PARAM_DEFINE_FLOAT(ASNN_HO_MAX_T, 2.00f);

/**
 * Maximum body tilt allowed for clean post-impact handoff
 *
 * @unit deg
 * @min 8.0
 * @max 35.0
 * @group Armor Strike NN
 */
PARAM_DEFINE_FLOAT(ASNN_HO_TILT, 20.0f);

/**
 * Maximum horizontal speed allowed for clean post-impact handoff
 *
 * @unit m/s
 * @min 0.30
 * @max 3.00
 * @group Armor Strike NN
 */
PARAM_DEFINE_FLOAT(ASNN_HO_VXY, 1.20f);

/**
 * Target PX4 mode on handoff or failsafe exit
 *
 * @value 0 Auto Smart (prior OFFBOARD/POSCTL/HOLD + indoor-safe fallback)
 * @value 1 HOLD (AUTO_LOITER, requires GPS)
 * @value 2 POSCTL (indoor-safe with RC)
 * @value 3 OFFBOARD (indoor-safe with companion)
 * @group Armor Strike NN
 */
PARAM_DEFINE_INT32(ASNN_EXIT_MODE, 0);
