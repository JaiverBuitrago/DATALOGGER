# ESP32-S3 ↔ STM32H563ZI SPI Link Architecture

## 1. Bus Selection Rationale

| Option | Verdict | Reason |
| :--- | :--- | :--- |
| **Shared `SPI1`** | Rejected | Dedicated to microSD (`Drivers/SD_SPI/sd_spi.c` + `GPDMA1_Ch4/Ch5`). `sd_spi.c` dynamically reconfigures `hspi1.Instance->CFG1.MBR` between `SPI_BAUDRATEPRESCALER_256` (line 168) and `SPI_BAUDRATEPRESCALER_4` (line 38), invokes `HAL_SPI_Abort(&hspi1)` on timeouts/errors (lines 147, 154, 388, 439), and requires the MCU to remain **SPI Master**. Sharing it with an ESP32-S3 would break SD timing and hot-plug reliability. |
| **`SPI3` / `SPI5` / `SPI6`** | Rejected | Pin conflicts with existing peripherals/buses mapped on the Nucleo-H563ZI. |
| **Dedicated `SPI4`** | **Selected** | 100% free on `GPIOE` (`PE11..PE14`, `GPIO_AF5_SPI4`), clocked from `PCLK2 = 64 MHz`, with dedicated `NSS` hardware chip-select and two handshake lines (`PE10`, `PE15`). Zero contention with microSD storage. |

## 2. Role & Bus Parameters

| Parameter | STM32H563ZI (Nucleo-H563ZI) | ESP32-S3 |
| :--- | :--- | :--- |
| Role | `SPI_MODE_SLAVE` | `SPI Master` |
| Clock | Slave (driven by ESP32-S3) | `4–8 MHz` |
| Chip Select (`NSS`) | `SPI_NSS_HARD_INPUT` (`PE11`, pull-up) | Dedicated GPIO CS (active LOW) |
| Data Frame | 8-bit, MSB-first, Full-duplex | 8-bit, MSB-first, Full-duplex |
| SPI Mode | Mode 0 (`CPOL = 0`, `CPHA = 0`) | Mode 0 (`CPOL = 0`, `CPHA = 0`) |
| Bus Clock Source | `PCLK2 = 64 MHz` | APB/SPI host clock |

## 3. Pinout Mapping (`GPIOE`)

| Signal | STM32 Pin | Macro (`Core/Inc/main.h`) | Mode / AF | Pull / Init State | Direction (MCU) |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `ESP_REQ` | `PE10` | `ESP_REQ_Pin` / `ESP_REQ_GPIO_Port` | `IT_RISING` (`EXTI10_IRQn`, IRQ `21`) | Pull-down | Input |
| `SPI4_NSS` | `PE11` | `SPI4_NSS_Pin` / `SPI4_NSS_GPIO_Port` | `AF_PP` (`GPIO_AF5_SPI4`) | Pull-up | Input |
| `SPI4_SCK` | `PE12` | `SPI4_SCK_Pin` / `SPI4_SCK_GPIO_Port` | `AF_PP` (`GPIO_AF5_SPI4`) | No pull | Input |
| `SPI4_MISO` | `PE13` | `SPI4_MISO_Pin` / `SPI4_MISO_GPIO_Port` | `AF_PP` (`GPIO_AF5_SPI4`) | No pull | Output |
| `SPI4_MOSI` | `PE14` | `SPI4_MOSI_Pin` / `SPI4_MOSI_GPIO_Port` | `AF_PP` (`GPIO_AF5_SPI4`) | No pull | Input |
| `MCU_RDY` | `PE15` | `MCU_RDY_Pin` / `MCU_RDY_GPIO_Port` | `OUTPUT_PP` | Init `LOW` (`GPIO_PIN_RESET`) | Output |

### Conflict Cross-Check

Verified against `Core/Inc/main.h`, `Core/Src/stm32h5xx_hal_msp.c`, and `Core/Inc/UiButtons.h` — **zero conflicts** found on `PE10..PE15` or `EXTI10_IRQn`:

- **`DEBUG_TRACE`**: `PE2..PE6` (`TRACE_CK`, `TRACE_D0..D3`) — no overlap.
- **UI Buttons (`UiButtons.h`)**: `OK=PF13`, `BACK=PF14`, `HOME=PF15`, `NEXT=PE9` — no overlap with `PE10..PE15`.
- **`RS485_DE`**: `PF12` — no overlap.
- **`LPUART1` (`PORT_485`)**: `PB6`/`PB7` — no overlap.
- **`I2C1` (OLED + DS3231)**: `PB8`/`PB9` — no overlap.
- **`USART3` (VCP/CLI)**, **`UART4/5/7/9`**, **`USART6`**: no `GPIOE` pins (`PC10/PC11`, `PC12`, `PG9/PG14`, etc.).
- **`ETH` (RMII)**: `PA1`, `PA2`, `PA7`, `PB15`, `PC1`, `PC4`, `PC5`, `PG11`, `PG13` — no overlap.
- **`USB` (`DRD_FS`)**: `PA4` (`VBUS_SENSE`), `PA11`, `PA12` — no overlap.
- **`UCPD1`**: `PA9`, `PB13`, `PB14`, `PG7` — no overlap.
- **`SPI1` (microSD)**: `PD14` (`SPI1_CS`) + `SPI1` SCK/MISO/MOSI — no overlap.
- **LEDs / `BUTTON_USER`**: no `PE10..PE15` pins.

## 4. DMA Channel Assignment (`GPDMA2`)

All `GPDMA1` channels (`Ch0..Ch7`) are already allocated (`UART4_RX`, `UART5_RX`, `USART6_RX`, `UART7_RX`, `SPI1_TX`, `SPI1_RX`, `UART9_RX`, `LPUART1_RX`). **`GPDMA2` is 100% free.**

| Handle (`Core/Inc/main.h`) | Channel | IRQn | Request | Direction | Width / Mode |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `handle_GPDMA2_Channel0` | `GPDMA2_Channel0` | `90` (`GPDMA2_Channel0_IRQn`) | `GPDMA2_REQUEST_SPI4_RX` | `DMA_PERIPH_TO_MEMORY` | Byte (`SRC=BYTE`, `DEST=BYTE`), `DMA_NORMAL` |
| `handle_GPDMA2_Channel1` | `GPDMA2_Channel1` | `91` (`GPDMA2_Channel1_IRQn`) | `GPDMA2_REQUEST_SPI4_TX` | `DMA_MEMORY_TO_PERIPH` | Byte (`SRC=BYTE`, `DEST=BYTE`), `DMA_NORMAL` |

> **Warning — Do NOT copy `SPI1_TX` DMA direction:**
> `Core/Src/stm32h5xx_hal_msp.c:251` configures `handle_GPDMA1_Channel4` (`GPDMA1_REQUEST_SPI1_TX`) with `DMA_PERIPH_TO_MEMORY` (existing bug in CubeMX-generated MSP). For `SPI4_TX` (`GPDMA2_Channel1`), **always** use `DMA_MEMORY_TO_PERIPH` with `SrcInc = DMA_SINC_INCREMENTED` and `DestInc = DMA_DINC_FIXED`.

## 5. Two-Phase Handshake Timing (`REQ`/`CMD` → `RDY`/`RSP`)

Because the STM32 operates as an **SPI Slave** inside a cooperative bare-metal loop, every transaction uses a deterministic two-phase handshake:

```mermaid
sequenceDiagram
    participant ESP as ESP32-S3 (Master)
    participant MCU as STM32H563ZI (Slave)

    Note over ESP,MCU: Idle: ESP_REQ=LOW, MCU_RDY=LOW, NSS=HIGH

    ESP->>MCU: 1. Assert ESP_REQ = HIGH (rising edge -> EXTI10_IRQn)
    Note right of MCU: Arm SPI4_RX DMA buffer<br/>for fixed CMD frame
    MCU->>ESP: 2. Assert MCU_RDY = HIGH (ready to clock CMD)
    ESP->>MCU: 3. NSS LOW -> Clock CMD frame (4-8 MHz) -> NSS HIGH
    MCU->>ESP: 4. Deassert MCU_RDY = LOW
    Note right of MCU: Parse CMD in bare-metal loop<br/>Prepare RSP frame + arm SPI4_TX DMA
    MCU->>ESP: 5. Assert MCU_RDY = HIGH (RSP ready)
    ESP->>MCU: 6. NSS LOW -> Clock RSP frame (4-8 MHz) -> NSS HIGH
    MCU->>ESP: 7. Deassert MCU_RDY = LOW
    ESP->>MCU: 8. Deassert ESP_REQ = LOW
```

## 6. Electrical Checklist

- [ ] **Logic levels:** Both STM32H563ZI (`VDD = 3.3 V`) and ESP32-S3 operate at `3.3 V` CMOS logic — direct connection without level shifters; verify no `5 V` tolerant assumptions on ESP32-S3 pins.
- [ ] **Common ground:** Connect a low-impedance `GND` reference between Nucleo-H563ZI and ESP32-S3 (short ground return alongside SPI wires).
- [ ] **UM3115 header check:** Confirm `PE10..PE15` on the Nucleo-H563ZI CN7/CN9/CN10 headers (per UM3115) are not bridged to conflicting solder bridges or onboard peripherals.
- [ ] **Signal integrity (4–8 MHz):** Keep jumper wires short (`<= 15 cm`), twist or run `SCK` next to `GND`, and avoid routing next to switching/relay/RS-485 driver lines.
- [ ] **Idle states:** External/internal pull-up on `SPI4_NSS` (`PE11`), pull-down on `ESP_REQ` (`PE10`), and `MCU_RDY` (`PE15`) initialized `LOW` before enabling SPI transactions to prevent spurious triggers at boot.
