# 基于 HiSpark WS63 的温湿度监测与云端控制系统

> 期末项目：AHT20 温湿度采集 → OLED 本地显示 → 华为云 IoTDA 上云 → 云端命令反向控制外设。
> 平台：HiSpark Studio + fbb_ws63 / ws63-liteos-app（LiteOS）。

## 功能特性

| 功能 | 实现 | 对应评分项 |
| --- | --- | --- |
| 温湿度采集 | AHT20，I2C1，1 秒一次 | 数据读取 |
| 本地显示 | SSD1306 OLED，`%.2f` 格式刷新 | 屏幕显示 |
| 云端上报 | MQTT 每 1 秒上报 `environment.temperature` / `environment.humidity` | 传感器数据上云 |
| 云端在线 | 设备接入华为云 IoTDA，在线可查 | 云平台在线 |
| 云端反向控制 | 控制台下发 `Beep` 命令 `ON`/`OFF` 控制 GPIO9 蜂鸣器 | 云端控制 |
| 按键控灯 | GPIO13 USER 键切换 GPIO05 SK6812 红/绿（初始红） | LED 灯 |
| 湿度告警 | 湿度 > 65% 强制红灯，按键切不动，降回后恢复 | LED 灯 |
| 命令响应 | 收到命令后回 `request_id` 同步响应，控制台不再超时 | 云端控制 |

## 硬件接线

| 模块 | 引脚 | 说明 |
| --- | --- | --- |
| AHT20 | I2C1 SCL=GPIO15, SDA=GPIO16，地址 0x38 | 温湿度传感器 |
| OLED SSD1306 | 与 AHT20 共用 I2C1 | 本地显示 |
| RGB 灯 SK6812 | GPIO05 | 按键切换红/绿 |
| USER 按键 | GPIO13 | 切换灯色，内部上拉 |
| 蜂鸣器 | GPIO9（PWM 通道 1，分组 1） | 云端命令控制 |

## 云端配置（华为云 IoTDA）

- 接入地址：`624a82a0b0.st1.iotda-device.cn-north-4.myhuaweicloud.com`
- 设备 ID：`6b1a690d7f2e6c302fb58467_147852369`
- WiFi：`iPhone` / `123456789`（请在 `wifi/wifi_connect.c` 中按实际热点修改）
- 属性上报 topic：`$oc/devices/{device_id}/sys/properties/report`
- 命令下发 topic：`$oc/devices/{device_id}/sys/commands/request_id={id}`
- 命令响应 topic：`$oc/devices/{device_id}/sys/commands/response/request_id={id}`
- 控制命令：`Beep`，参数名 `beep`，参数值 `ON` / `OFF`（必须大写）

> 注意：仓库中的 WiFi 名称/密码与设备凭据用于课程演示，提交公开仓库前请确认是否需要脱敏。

## 目录结构

```
relic_monitor/
├── mqtt_demo.c / .h        # 主程序：MQTT 任务 + 环境任务 + 命令响应
├── environment/            # AHT20 驱动 + OLED 显示 + 按键/灯/湿度告警逻辑
├── beep/                   # PWM 蜂鸣器驱动（OFF 占空比清零）
├── cjson/                  # 命令 JSON 解析
├── wifi/                   # WiFi 连接配置
├── CMakeLists.txt          # 工程构建配置
├── docs/
│   ├── 一页方案说明.html    # 可打印 A4 的方案说明
│   ├── 上台讲解稿.html      # 5 分钟四人分工讲解稿
│   ├── 主程序流程图.svg
│   └── 说明.md             # 功能与修复清单、烧录验收步骤
└── README_SDK_original.md  # SDK 原始 README
```

## 构建与烧录

1. HiSpark Studio 打开工程，`Clean → Rebuild`。
2. 烧录到开发板，复位。
3. 串口（115200）应持续出现 `temperature = ...` 与 `delivery confirmed`。
4. 华为云控制台设备在线后，下发 `Beep` 命令验证 `ON`/`OFF`。

## 关键修复记录

- **队列非阻塞**：写队列由 `OSAL_WAIT_FOREVER` 改为 `OSAL_MSGQ_NO_WAIT`，队列满丢包不卡死，避免上云后灯停、数据停。
- **ABI 签名**：`uapi_tcxo_delay_count` 声明由 `uint16_t` 修正为 `uint64_t`，解决按键一按就死循环卡在红灯的问题。
- **命令响应**：收到命令后回带同一 `request_id` 的 response，解决控制台"响应失败或超时"。
- **蜂鸣器 OFF**：PWM V151 的 `stop` 会停在当时电平，OFF 时先把占空比清零再停，确保真正静音。
- **payload 拷贝**：命令回调用内嵌数组拷贝消息，避免野指针；`resize` 每轮重置，避免队列读尺寸递减。
