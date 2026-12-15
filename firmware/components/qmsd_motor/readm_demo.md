# qmsd_motor 基础初始化与控制调用 Demo

本文档给出 `qmsd_motor` 组件最常用的初始化和控制调用方式，便于快速接入。

## 1. 头文件

```c
#include "driver/gpio.h"
#include "qmsd_board_pin.h"
#include "runing_motor.h"
```

> 说明：  
> `qmsd_motor_init()` 在 `qmsd_motor.c` 内部会调用 `qmsd_runing_motor_init()`，通常业务侧只需调用一次 `qmsd_motor_init()` 即可完成底层 PWM + 电机状态机初始化。

---

## 2. 基础初始化（建议在系统启动时执行一次）

```c
void app_motor_init(void)
{
    // 1) 先使能舵机电源控制引脚（关键）
    gpio_pad_select_gpio(BOARD_POWER_PWM_PIN);
    gpio_set_direction(BOARD_POWER_PWM_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(BOARD_POWER_PWM_PIN, 1);

    // 可选：确保主电源使能脚也是高电平（按你的硬件上电策略决定）
    // gpio_pad_select_gpio(BOARD_POWER_EN_PIN);
    // gpio_set_direction(BOARD_POWER_EN_PIN, GPIO_MODE_OUTPUT);
    // gpio_set_level(BOARD_POWER_EN_PIN, 1);

    // 初始化舵机底层 + 运行状态机任务
    qmsd_motor_init();

    // 可选：执行开机动作
    qmsd_motor_set_state(MOTOR_STATE_TURN_ON);
}
```

---

## 3. 常用状态控制

```c
void app_motor_state_demo(void)
{
    // 说话中（有声音输出）
    qmsd_motor_set_state(MOTOR_STATE_PLAYER_ING);

    // 静默中（无声音输出）
    qmsd_motor_set_state(MOTOR_STATE_SILENT_ING);

    // 睡眠动作
    qmsd_motor_set_state(MOTOR_STATE_SLEEP_ING);

    // 关机动作
    qmsd_motor_set_state(MOTOR_STATE_TURN_OFF);

    // 复位所有舵机（也可用 qmsd_motor_reset_all()）
    qmsd_motor_set_state(MOTOR_STATE_RESET_ALL_MOTOR);
}
```

---

## 4. 表情动作调用

### 4.1 指定持续时间

```c
void app_motor_expression_demo(void)
{
    // 中文表情
    qmsd_motor_set_expression("张开嘴巴", 3000);
    qmsd_motor_set_expression("翻个白眼", 2000);

    // 英文表情
    qmsd_motor_set_expression("Happy", 2500);
    qmsd_motor_set_expression("Confident", 2500);
}
```

### 4.2 随机持续时间（1000~3000ms）

```c
void app_motor_expression_random_time_demo(void)
{
    // duration_ms 传 0 时，内部随机 1000~3000ms
    qmsd_motor_set_expression("Cute", 0);
}
```

---

## 5. 自动命令接口（可选）

```c
void app_motor_auto_demo(void)
{
    // 设置状态
    qmsd_motor_set_status_auto(CMD_SET_STATE, MOTOR_STATE_PLAYER_ING, NULL);

    // 设置表情（持续时间内部随机）
    qmsd_motor_set_status_auto(CMD_SET_EXPRESSION, MOTOR_STATE_IDLE, "Quirky");

    // 复位所有舵机
    qmsd_motor_set_status_auto(CMD_RESET_ALL, MOTOR_STATE_IDLE, NULL);
}
```

---

## 6. 锁定/解锁（防误动作）

```c
void app_motor_lock_demo(void)
{
    qmsd_motor_lock();   // 锁定后，除 TURN_OFF 外，其它动作会被忽略

    // ...例如升级、异常保护期间...

    qmsd_motor_unlock(); // 恢复动作
}
```

---

## 7. 可用状态与常见表情名

### 7.1 状态（`MotorState`）

- `MOTOR_STATE_IDLE`
- `MOTOR_STATE_PLAYER_ING`
- `MOTOR_STATE_SILENT_ING`
- `MOTOR_STATE_TURN_ON`
- `MOTOR_STATE_TURN_OFF`
- `MOTOR_STATE_SLEEP_ING`
- `MOTOR_STATE_EXPRESSION`
- `MOTOR_STATE_RESET_ALL_MOTOR`

### 7.2 表情名（`qmsd_motor_set_expression`）

英文：
- `Happy`
- `Surprised`
- `Angry`
- `Aggrieved`
- `Sleepy`
- `Disdain`
- `Cute`
- `Quirky`
- `Confident`

中文：
- `张开嘴巴`
- `闭上嘴巴`
- `翻个白眼`
- `眼睛向上`
- `眼睛向下`
- `眼睛向左`
- `眼睛向右`
- `闭上眼睛`
- `动一下鼻子`
- `动一下眉毛`
- `眨一下眼睛`

---

## 8. 一段完整接入示例

```c
void app_motor_flow_example(void)
{
    qmsd_motor_init();

    // 开机动作
    qmsd_motor_set_state(MOTOR_STATE_TURN_ON);

    // 进入说话状态
    qmsd_motor_set_state(MOTOR_STATE_PLAYER_ING);

    // 执行一个表情
    qmsd_motor_set_expression("Happy", 2000);

    // 回到静默
    qmsd_motor_set_state(MOTOR_STATE_SILENT_ING);

    // 需要时复位
    qmsd_motor_reset_all();
}
```

---

## 9. 注意事项

- 舵机控制前需先使能 `BOARD_POWER_PWM_PIN`（当前板级定义为 `11`），否则可能出现“接口调用正常但舵机不动作”。
- `qmsd_motor_init()` 建议只调用一次，避免重复创建任务/队列。
- 表情名必须与内部映射一致，否则会进入错误日志分支（Expression not found）。
- 业务线程可直接调用 `qmsd_motor_set_state()` / `qmsd_motor_set_expression()`，底层通过队列串行处理。
- 如果你希望“先做表情再播报”或“先播报再做表情”，建议在业务层控制调用时序，不要并发乱序下发。
