# DM-FC01 室内漂移：2026-11-13 分支说明

分支 `codex/dm-fc01-takeoff-drift-evidence`。本次没有连接飞控、导入参数、烧录或启动电机。

## 日志确认的现象

- 新日志使用自稳起飞再切 Position。自稳只控姿态，不会消除水平速度；例如
  `16_59_43` 第3秒，横滚目标0°、估计横滚约5.7°，水平输入为零，飞机仍会产生横向运动。
  不能仅靠“遥控器回中”保证垂直起飞。
- `16_58_48` 仍由 ICM45686 对应的 EKF1 开始，8.728秒报告 filter fault 后切到
  BMI088 的 EKF0。`17_07_22` 重启后又由0切到1。CAL_*_PRIO=75/25 并不能锁定多EKF的选择。
- 后几次 BMI088 已经是主估计，仍有漂移，因此排除 ICM45686 只是隔离已知风险，不能单独解释全部漂移。
- `17_00_03` 的 EV XY 观测在7.33～12.33秒连续几秒近似不变，方差约13.7～15.5 m²；
  `17_00_52` 在13.79～19.28秒也出现近似不变，方差约48～50.7 m²。
  标准差是方差的平方根，分别约3.7～3.9m和6.9～7.1m。`fused=true` 不代表精准定位。
  这些是传给EKF的观测统计，不能仅凭低速记录的aid话题断定串口断流或模组固件故障。
- `SDLOG_PROFILE=17` 没有原始 `vehicle_visual_odometry`。无法离线确认质量、重置、
  机体系速度方向、传输延迟、安装朝向和实际输入帧率；不得从2Hz aid日志推断VIO只有2Hz。
- 无磁力计不是必然故障：可使用视觉航向。厂商推荐 `EKF2_EV_CTRL=9`、`EKF2_HGT_REF=2`，
  当前已经符合。没有证据支持强行增大视觉权重、改PID或用磁北替代视觉航向。
- Takeoff 完成后进入 Hold，因为缺全局定位触发 Land 的路径仍在新日志重复。
  0.5m目标又小于原有高度接受范围，空中切入可能很快报告完成。

## 本次改动

1. 撤去此前未提交的 Navigator 本地 Takeoff 自定义补丁及其测试，恢复 `devb` 的导航源码。
   撤回前文件和哈希保存在调试记录 `11.13/drift_1654/before_source/`，不会丢失。
   不再声称“仅有本地定位时，拨Takeoff即可自动悬停”。
2. 新增离线参数包生成器和可回退参数文件，只作用于已验证设备ID的这台飞机：
   使用标准单EKF/传感器选择路径，禁用异常ICM45686参与估计，保留BMI088校准；开启原始视觉和传感器对比日志。
3. 中档从 Takeoff 改成 **Position Slow**，保留自稳回退档、原有末档Position及CH8急停。
   原版普通Position手动速度参数最小为3m/s，因此普通Position从10降至3m/s，
   通过原生Position Slow将中档水平速度限为1m/s、上下速度0.4m/s；普通Position上下上限各0.5m/s。
   未映射AUX或收到外部速度限值指令时，Slow使用这些默认限制；生成器拒绝已有AUX限速映射的配置。
   这些限制只约束速度指令，不保证估计错误时实际速度受限。不改自动降落速度。
4. 不修改IMU驱动、EKF融合算法、姿态/速度控制器、PID、校准偏移、视觉置信度、ESC或悬停推力。
   没有自动执行配置的启动脚本；单独烧录固件**不会**覆盖机上已有参数。

## 使用与回退

先导出机上最新参数。离线生成器输入完整ULog；输入日志可能不等于当前机上设置，因此导入前必须比较。
实例ID或开关不匹配会拒绝生成，已有输出目录也不会覆盖。

```sh
/usr/bin/python3 Tools/dm_fc01/prepare_indoor_profile.py /absolute/path/new.ulg /absolute/path/new-profile
/usr/bin/python3 Tools/dm_fc01/inspect_vision_log.py /absolute/path/new.ulg
/usr/bin/python3 -m unittest discover -s Tools/dm_fc01 -v
```

`apply.params` / `rollback.params` 是QGC文本参数文件，不是NSH `param import`使用的BSON。
在拆桨、未解锁时通过QGC参数页面导入，检查差异后重启；回退同样导入 `rollback.params` 并重启。
禁用ICM后失去IMU冗余，这是排故隔离，不是修复该传感器。

## 地面验收顺序（不需要再次冒险试飞）

1. 固定机架、拆桨，重启后确认 `estimator_sensor_bias` 的加速度/陀螺仪设备分别是
   6946826/6684682，确认 `sensor_selection` 也是这两个ID。
   单EKF模式不应继续依赖 `estimator_selector_status.primary_instance` 来识别IMU。
2. 确认中档实际显示 Position Slow，所有摇杆回中时roll/pitch/yaw为0，CH8急停正常。油门最低时不应起飞。
3. 用模块指示灯和微空助手检查镜头、安装箭头、纹理、照明、跟踪状态；稳定5V，机架和线不挡镜头，
   先让MicoVIO完整重新上电并初始化，避免把撞击后持续高协方差的状态直接带入下一次起飞。
4. 录制一次拆桨地面路径：对齐机头与视觉参考后前移、右移、抬高，分别约30～50cm并停稳。
   检查原始视觉x/y/z方向及尺度、机体系速度符号、quality/reset和协方差，同时对比飞控局部位置。
   相机自身的ToF准确不代表水平视觉跟踪准确。
5. 若原始位置仍长时间不变且协方差数m²以上，停止于模组跟踪/供电/场景/安装排查；
   不要把 `EKF2_EV_NOISE_MD` 改成固定小噪声来强迫相信它。若原始视觉正确而本地估计不同，再查时延和安装偏移。
6. 此前Motor1间歇启动未得到硬件交叉验证。确认四路可靠性、重心、机架和桨无损；日志没有电调RPM，
   不能据此排除电机/电调问题。姿态目标0°与实际偏角也不能在缺乏独立姿态参考时直接归因于电机。

上述步骤完成前，本分支和参数包不构成飞行验收通过。不能承诺仅凭软件就保证垂直起降。

## 参考

- https://micoair.com/zh/docs/sensors/visual-inertial-odometry-sensor/micovio
- https://docs.px4.io/main/en/ros/external_position_estimation
- `src/modules/ekf2/EKF2.cpp`：SENS_IMU_MODE 与多EKF启动路径。
- `src/modules/sensors/vehicle_imu/VehicleIMU.cpp`：禁用校准优先级后的发布处理。
- `src/modules/commander/ModeUtil/mode_requirements.cpp`：Hold需要global position。
