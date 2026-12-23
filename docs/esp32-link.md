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

## 3. Pinout Mapping (ESP32-S3 DevKitC-1 ↔ NUCLEO-H563ZI `GPIOE`, 3.3 V)

| Signal | ESP32-S3 Pin | ESP32-S3 Role / Config | Direction | STM32 Pin (`GPIOE`) | Macro (`Core/Inc/main.h`) | STM32 Mode / Pull / Init |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| `ESP_REQ` | `GPIO14` | `OUTPUT`, init `LOW` | `->` | `PE10` | `ESP_REQ_Pin` / `ESP_REQ_GPIO_Port` | `IT_RISING` (`EXTI10_IRQn`, IRQ `21`), pull-down |
| `SPI4_NSS` | `GPIO10` | `FSPICS0`, HW CS active `LOW` | `->` | `PE11` | `SPI4_NSS_Pin` / `SPI4_NSS_GPIO_Port` | `AF_PP` (`GPIO_AF5_SPI4`) hard input, pull-up |
| `SPI4_SCK` | `GPIO12` | `FSPICLK` (`4 MHz` default / `8 MHz` cfg) | `->` | `PE12` | `SPI4_SCK_Pin` / `SPI4_SCK_GPIO_Port` | `AF_PP` (`GPIO_AF5_SPI4`) input, no pull |
| `SPI4_MISO` | `GPIO13` | `FSPIQ` (`MISO`) | `<-` | `PE13` | `SPI4_MISO_Pin` / `SPI4_MISO_GPIO_Port` | `AF_PP` (`GPIO_AF5_SPI4`) output, no pull |
| `SPI4_MOSI` | `GPIO11` | `FSPID` (`MOSI`) | `->` | `PE14` | `SPI4_MOSI_Pin` / `SPI4_MOSI_GPIO_Port` | `AF_PP` (`GPIO_AF5_SPI4`) input, no pull |
| `MCU_RDY` | `GPIO9` | `INPUT`, pull-down + ISR `ANYEDGE` | `<-` | `PE15` | `MCU_RDY_Pin` / `MCU_RDY_GPIO_Port` | `OUTPUT_PP`, init `LOW` (`GPIO_PIN_RESET`) |
| `GND` | `GND` | Common 3.3 V logic reference | `<->` | `GND` | — | Low-impedance return (`<= 15 cm`) |

> **ESP32-S3 Native FSPI IOMUX:** `GPIO9..14` map `SPI2_HOST` (`FSPI`) directly through the native FSPI IOMUX (`GPIO10=FSPICS0`, `GPIO11=FSPID`, `GPIO12=FSPICLK`, `GPIO13=FSPIQ`) with `quadwp_io_num = -1` and `quadhd_io_num = -1` (standard 4-wire SPI, freeing `GPIO9` and `GPIO14` as general-purpose handshake lines).

### Conflict Cross-Check

#### ESP32-S3 DevKitC-1 (`GPIO9..14`)

Verified against ESP32-S3 datasheet pin constraints — **zero conflicts** with reserved or strapping pins (avoided GPIOs):

- **Strapping pins (`GPIO0`, `GPIO3`, `GPIO45`, `GPIO46`):** Avoided.
- **Octal/Quad SPI Flash & PSRAM (`GPIO26..37`):** Avoided.
- **Native USB-OTG / USB-Serial-JTAG (`GPIO19`, `GPIO20`):** Avoided.
- **UART0 console (`GPIO43`, `GPIO44`):** Avoided.
- **JTAG (`GPIO39..42`):** Avoided.
- **32.768 kHz XTAL (`GPIO15`, `GPIO16`):** Avoided.
- **Onboard RGB LED (`GPIO38` / `GPIO48`, board-revision dependent):** Avoided.

#### STM32H563ZI (`PE10..PE15`)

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
| `handle_GPDMA2_Channel6` | `GPDMA2_Channel6` | `96` (`GPDMA2_Channel6_IRQn`) | `GPDMA2_REQUEST_SPI4_RX` | `DMA_PERIPH_TO_MEMORY` | Byte (`SRC=BYTE`, `DEST=BYTE`), `DMA_NORMAL` |
| `handle_GPDMA2_Channel7` | `GPDMA2_Channel7` | `97` (`GPDMA2_Channel7_IRQn`) | `GPDMA2_REQUEST_SPI4_TX` | `DMA_MEMORY_TO_PERIPH` | Byte (`SRC=BYTE`, `DEST=BYTE`), `DMA_NORMAL` |

> **Warning — Do NOT copy `SPI1_TX` DMA direction:**
> `Core/Src/stm32h5xx_hal_msp.c:251` configures `handle_GPDMA1_Channel4` (`GPDMA1_REQUEST_SPI1_TX`) with `DMA_PERIPH_TO_MEMORY` (existing bug in CubeMX-generated MSP). For `SPI4_TX` (`GPDMA2_Channel7`), **always** use `DMA_MEMORY_TO_PERIPH` with `SrcInc = DMA_SINC_INCREMENTED` and `DestInc = DMA_DINC_FIXED`.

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
- [ ] **Common ground (`<= 15 cm`):** Connect a low-impedance `GND` reference between Nucleo-H563ZI and ESP32-S3 DevKitC-1 (`<= 15 cm` short ground return alongside the SPI wires).
- [ ] **UM3115 header check:** Before powering/wiring, verify `PE10..PE15` positions on the Nucleo-H563ZI `CN7`/`CN9`/`CN10` Morpho/Arduino headers against ST **UM3115** (and confirm no conflicting solder bridges or onboard peripherals).
- [ ] **Signal integrity (4–8 MHz):** Keep jumper wires short (`<= 15 cm`), twist or run `SCK` next to `GND`, and avoid routing next to switching/relay/RS-485 driver lines.
- [ ] **Idle states:** External/internal pull-up on `SPI4_NSS` (`PE11`), pull-down on `ESP_REQ` (`PE10`), and `MCU_RDY` (`PE15`) initialized `LOW` before enabling SPI transactions to prevent spurious triggers at boot.

## 7. Checklist de Validación HIL End-to-End (`ESP32-S3 COM11 ↔ STM32 COM3`)

> **Estado en banco (2026-12-23):** **Validado en hardware** para arranque, handshake de 2 fases, comandos básicos (`ping`/`status`/`selftest`), estrés sostenido (`stress 100` + `stress 500` + regresión `stress 500`, `2220` tramas acumuladas, `0` errores) y recuperación por reset (`esplink reset` + reset RTS del ESP32-S3). Queda opcional/pendiente únicamente la prueba física de desconexión de cable (`MCU_RDY` / `MISO`).

1. **Pre-check eléctrico y cableado físico:**
   - [x] Verificar con la placa desenergizada el mapeo `ESP32-S3 GPIO9..14 + GND ↔ NUCLEO-H563ZI PE10..PE15 + GND` a `3.3 V` CMOS (sin adaptar niveles a `5 V`).
   - [x] Contrastar `PE10..PE15` en los conectores `CN7`/`CN9`/`CN10` contra ST **UM3115** (sin puentes o periféricos en conflicto).
   - [x] Confirmar referencia común `GND <= 15 cm` junto al haz SPI (`SCK`, `MOSI`, `MISO`, `NSS`).

2. **Compilación, carga y monitor en ESP32-S3 (`COM11`):**
   - [x] Flashear el firmware de `esp32_link` en `COM11`:
     ```powershell
     C:\Users\josep\AppData\Local\Programs\Python\Python311\Scripts\pio.exe run -d esp32_link -e esp32s3 -t upload
     ```
   - [x] Abrir el monitor serie de ESP32-S3 (`COM11`, `115200` baud):
     ```powershell
     C:\Users\josep\AppData\Local\Programs\Python\Python311\Scripts\pio.exe device monitor -d esp32_link -b 115200
     ```

3. **Verificación de estado inicial en STM32 (`COM3`):**
   - [x] En la CLI de la Nucleo-H563ZI (`COM3`, `115200 8N1`), ejecutar `esplink status`.
   - [x] Confirmar `state=ARMED_IDLE`.
     - *Nota:* `esplink reset` (`Core/Src/EspLink.c:396-406`) reinicia `SPI4` y la máquina de estados a `ARMED_IDLE`, **sin** limpiar los contadores acumulados `s_stats`.
     - *Nota:* `HAL_SPI_ErrorCallback` ya está enlazada a `EspLink_OnSpiError()` para `hspi4` en `Drivers/SD_SPI/sd_spi.c:132-144`.
     - *Nota:* Al abrir `COM11` con `pyserial`, los pulsos DTR/RTS del puente USB-UART pueden reiniciar el ESP32-S3 (`stats` vuelve a 0).

4. **Pruebas funcionales (`selftest`, `stress 100` y `stress 500`):**
   - [x] En ESP32-S3 (`COM11`), ejecutar `selftest` -> `5/5 PASS` (`PING`, `GET_STATUS`, `GET_ALARMS`, `LIST_DRIVERS`, `GET_CONFIG`, RTT `3.014–3.104 ms`).
   - [x] En ESP32-S3 (`COM11`), ejecutar `stress 100` -> `pass=100 fail=0 | RTT min=2.971 ms max=3.068 ms avg=3.000 ms (200 tx)`.
   - [x] En ESP32-S3 (`COM11`), ejecutar `stress 500` -> `pass=500 fail=0 | RTT min=2.975 ms max=3.315 ms avg=3.000 ms (1000 tx)`.
   - [x] Regresión final (`US-05`): `selftest 5/5 PASS` (`3.018–3.099 ms`) + `stress 500` `pass=500 fail=0 | RTT min=2.976 ms max=3.049 ms avg=3.000 ms (1000 tx)`.
   - [x] En STM32 (`COM3`), `esplink status` -> `state=ARMED_IDLE rx=2220 tx=2220 crcErr=0 protoErr=0 spiErr=0 to=0 reqIrq=2220 lastSt=0`.

5. **Inyección de fallos y recuperación (`esplink reset`, reset MCU y `MCU_RDY`/`MISO`):**
   - [x] Recuperación automática tras `esplink reset` (`COM3`, espera `400 ms`) -> `ping` recuperado (`2.984 ms`), `s_stats` preservado y `state=ARMED_IDLE`.
   - [x] Recuperación automática tras reset hardware por RTS del ESP32-S3 (`COM11`) -> `COM3` permaneció en `ARMED_IDLE`, `ping` (`3.093 ms`) y `selftest` `5/5 PASS`.
   - [x] Desconexión física de `MCU_RDY` (`GPIO9 ↔ PE15`): `ping` devolvió timeout limpio (`FAIL res=ERR_SPI rtt=550.468 ms`, `to_cmd=1`, `tx_err=1`), STM32 incrementó `to=0 -> 1` y `reqIrq=2220 -> 2221` regresando a `state=ARMED_IDLE`. Al reconectar, recuperación inmediata (`ping` `3.080 ms`, `selftest 5/5 PASS` en `3.001–3.094 ms`, `rx=2226 tx=2226 crcErr=0 protoErr=0 spiErr=0 to=1`).

## 8. Métricas Finales Validadas (`US-04`: `1024 B` + `BurstLength=4` + `8 MHz`)

| Parámetro | Valor Validado |
| :--- | :--- |
| Frame size (`ESP_FRAME_SIZE`) | `1024 B` (4-byte aligned, `1024 % 4 == 0`) |
| ESP32-S3 SPI clock (`ESP_LINK_SPI_HZ`) | `8 MHz` (`8000000`, `esp_pins.h` + `platformio.ini`) |
| STM32 `GPDMA2_Channel6` (`SPI4_RX`) | `SrcBurstLength=1` (periférico), `DestBurstLength=4` (memoria) |
| STM32 `GPDMA2_Channel7` (`SPI4_TX`) | `SrcBurstLength=4` (memoria), `DestBurstLength=1` (periférico) |
| STM32 `selftest` (`COM3`) | `PASS fails=0` |
| ESP32-S3 `selftest` (`COM11`) | `5/5 PASS` (`PING 9.251 ms`, `GET_STATUS 9.391 ms`, `GET_ALARMS 9.301 ms`, `LIST_DRIVERS 9.394 ms`, `GET_CONFIG 9.303 ms`) |
| ESP32-S3 `stress 500` (`1000 tx`) | `pass=500 fail=0 \| RTT min=9.213 ms max=12.100 ms avg=9.245 ms` |
| Contadores STM32 (delta en prueba) | `crcErr=0 protoErr=0 spiErr=0 toDelta=0` (`rx=1077->2087`, `tx=1075->2086`, `reqIrq=1168->2179`, `lastSt=0`) |
| Recuperación tras `esplink reset` | `OK reset state=ARMED_IDLE` → `ping` `9.267 ms` (`ESP_ST_OK`, `HELLO_STM32`) |
| Memoria STM32H563ZI (`DATALOGGER.elf`) | `text=260240 B`, `data=692 B`, `bss=127408 B` (`dec=388340 B`) |
| Memoria ESP32-S3 (`huge_app.csv`) | `RAM 22.8% (74604 / 327680 B)`, `Flash 41.6% (1308277 / 3145728 B)` |

> *Nota sobre `to=88` acumulado en el arranque:* El contador `to=88` se acumuló en el intervalo previo mientras ESP32-S3 se compilaba/flasheaba en `COM11`; durante toda la suite de regresión (`selftest` + `stress 500` + `esplink reset` + `ping`), `to` se mantuvo constante en `88` (`0` nuevos timeouts).


