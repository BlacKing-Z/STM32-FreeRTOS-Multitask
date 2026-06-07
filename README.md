<div align="right"><a href="#中文">中文说明 ↓</a></div>

# FreeRTOS Multitasking on STM32

A FreeRTOS port onto an STM32F103 StdPeriph project, demonstrating task scheduling and
the three core inter-task mechanisms: **queue**, **mutex**, and **ISR semaphore**.

## Tasks
| Task | Priority | Job |
|---|---|---|
| SensorTask | 3 | Sample the rotary encoder periodically, push to a queue |
| CommTask | 2 | Block on the queue, report over UART |
| DisplayTask | 2 | Show position & state on the OLED |
| LedTask | 1 | LED state machine: normal slow-blink / alarm fast-blink |

## FreeRTOS mechanisms used
- **Queue** — thread-safe SensorTask → CommTask data passing; CommTask blocks (yields CPU) when empty.
- **Mutex** — protects the shared OLED, with priority inheritance.
- **Binary semaphore + `xSemaphoreGiveFromISR`** — KEY0 interrupt → LedTask event sync (toggle alarm).
- Interrupt priorities set to satisfy `configMAX_SYSCALL_INTERRUPT_PRIORITY`.

## Wiring
| Peripheral | Pin |
|---|---|
| LED1 (normal slow-blink) | PD2 |
| LED0 (alarm fast-blink) | PA8 |
| KEY0 (toggle alarm, interrupt) | PC5 |
| Rotary encoder A/B | PA6 / PA7 |
| OLED SCL / SDA | PC10 / PB15 |
| UART TX | PA9 (115200) |

## Build
Open `Template Project.uvprojx` in Keil MDK, build & flash. Turn the encoder to change
the position value (printed over UART); press KEY0 to enter/exit the alarm state.

---
<a name="中文"></a>

# STM32 上的 FreeRTOS 多任务

在 STM32F103 标准库工程上移植 FreeRTOS，演示任务调度与三种核心任务间机制：
**消息队列**、**互斥量**、**中断信号量**。

## 任务设计
| 任务 | 优先级 | 职责 |
|---|---|---|
| SensorTask | 3 | 周期采集旋转编码器，送入队列 |
| CommTask | 2 | 阻塞读队列，串口上报 |
| DisplayTask | 2 | OLED 显示位置与状态 |
| LedTask | 1 | LED 状态机：正常慢闪 / 告警快闪 |

## 用到的 FreeRTOS 机制
- **消息队列** —— SensorTask→CommTask 线程安全传数据，队列空时 CommTask 阻塞让出 CPU。
- **互斥量** —— 保护共享 OLED，带优先级继承。
- **二值信号量 + `xSemaphoreGiveFromISR`** —— KEY0 中断 → LedTask 事件同步切换告警态。
- 中断优先级满足 `configMAX_SYSCALL_INTERRUPT_PRIORITY` 约束。

## 接线
| 外设 | 引脚 |
|---|---|
| LED1（正常慢闪） | PD2 |
| LED0（告警快闪） | PA8 |
| KEY0（切换告警，中断） | PC5 |
| 旋转编码器 A/B | PA6 / PA7 |
| OLED SCL/SDA | PC10 / PB15 |
| 串口 TX | PA9（115200） |

## 编译
Keil 打开 `Template Project.uvprojx` 编译烧录。

## 效果
- 上电后 OLED 显示位置与状态、LED1 慢闪；转动编码器位置值变化并串口上报；
- 按 KEY0 进入告警态（LED0 快闪、OLED 显示 ALARM），再按恢复。
