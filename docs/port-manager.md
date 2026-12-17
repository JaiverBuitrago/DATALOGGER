# PortManager

Documentación técnica de la capa de transporte y coordinación de puertos UART en el firmware **DATALOGGER**.

---

## 1. Propósito

`PortManager` es la responsable de:

- **Transportar bytes** entre el MCU y los sensores conectados por UART usando **DMA (GPDMA)**.
- **Planificar transmisiones** por comando: periodo, timeout, marco de trama.
- **Entregar buffers** al driver correspondiente mediante el contrato `driver_vtable_t`.
- Administrar el **estado de cada puerto** de forma independiente y no bloqueante.

### Principio general

> **PortManager conoce cómo transportar la información. El driver conoce qué necesita el sensor.**

PortManager nunca interpreta el contenido de los datos recibidos; solo los entrega al driver con su
longitud y el índice de puerto. El driver se encarga de parsear, validar y acumular.

---

## 2. Restricciones de sistema

| Restricción | Detalle |
| :--- | :--- |
| **Sin RTOS** | Prohibido `HAL_Delay()`, mutex/semáforos, polling para tiempos críticos. |
| **DMA (GPDMA)** | 16 canales disponibles; asignación **estática** decidida en `INIT`. |
| **MCU** | STM32H563ZI (640 KB RAM, 2 MB Flash). |
| **Carga esperada** | 5–6 sensores UART simultáneos, 1–3 comandos cada uno, periodo 1 s…60 s. |
| **Loop principal** | Polling puro de flags (`while(1) { revisar flags; }`); sin `WFI` todavía. |
| **Memoria RX** | 6144 bytes totales (`MAX_TOTAL_RX_MEMORY`), compartidos por todos los puertos. |
| **Comandos totales** | `MAX_COMMANDS_TOTAL = 40`; límite global de comandos registrados (`TOTAL_PORTS = 10`). |

### Memoria RX

- **Bloques ping-pong** por comando: cada driver indica `expected_rx_len` y `maxResponseSize`.
- El tamaño real del bloque se calcula como suma de longitudes de todos los comandos de ese driver.
- No se usa asignación dinámica: la memoria se reserva en `INIT` y permanece fija mientras el puerto
  esté activo.

---

## 3. Máquina de estados de puerto

Cada puerto tiene su propio estado `PortState_t`. Los estados posibles:

- `PORT_OFF` — Puerto no registrado.
- `PORT_IDLE` — Sin transmisión ni recepción activa.
- `PORT_TX` — DMA enviando un comando.
- `PORT_WAIT_RX` — Esperando respuesta por UART IDLE.
- `PORT_DATA_READY` — Buffer recibido y listo para `on_data_received`.
- `PORT_TIMEOUT` — No se recibió respuesta a tiempo.
- `PORT_ERROR` — Fallo de UART/DMA; notificado al driver.

### Flujo típico por comando

```mermaid
flowchart TB
    IDLE --> SEND_CMD: timer de TX vencido
    SEND_CMD --> WAIT_RX: DMA completa transmisión
    WAIT_RX --> DATA_READY: UART IDLE detectado (longitud rx)
    WAIT_RX --> TIMEOUT: HAL_GetTick() > inicio + timeoutMs
    TIMEOUT --> IDLE: escribir "TIMEOUT" en buffer + on_error
    DATA_READY --> IDLE: on_data_received + liberación de buffer
```

### Transiciones clave

| Transición | Qué ocurre |
| :--- | :--- |
| **INIT → GET_CMD** | Ejecución única al registrar el puerto. El driver entrega `uart_config_t` y `port_cmd_table_t`. |
| **GET_CMD → SEND_CMD** | PortManager configura UART, GPDMA, buffers y timers. Nunca vuelve a preguntar al driver. |
| **SEND_CMD** | ISR de timer transmite el comando vía DMA; luego retorna a `WAIT_RX`. |
| **WAIT_RX → DATA_READY** | Evento *UART IDLE* dispara el callback `on_data_received(port, data, len)`. |
| **WAIT_RX → TIMEOUT** | `HAL_GetTick()` supera `periodInicio + timeoutMs`. Se escribe `TIMEOUT` y se notifica. |
| **DATA_READY → IDLE** | Driver procesa, libera el buffer explícitamente; loop reanuda. |
| **Cualquier estado → PORT_ERROR** | `HAL_UART_ErrorCallback` o fallo de DMA. |

---

## 4. Contrato Driver ↔ PortManager

### Estructura `driver_vtable_t`

```c
typedef struct {
    /* Ejecución única, al inicio (GET_CMD). */
    void (*get_config)(uart_config_t *out_cfg,
                       port_cmd_table_t *out_cmds);

    /* Loop principal, nunca ISR. Entrega puntero + longitud, efímero. */
    void (*on_data_received)(uint8_t cmd_id,
                              const uint8_t *data,
                              uint16_t len);

    /* Loop principal. Notifica error de transporte. Driver decide acción. */
    port_action_t (*on_error)(uint8_t cmd_id, port_error_t error);
} driver_vtable_t;
```

### Reglas de comportamiento

| Regla | Descripción |
| :--- | :--- |
| **`cmd_id` opaco** | PortManager lo recorre por posición para planificar, pero **nunca lo interpreta**. Solo lo conserva y lo devuelve al driver. |
| **Periodicidad TX con prioridad absoluta** | Cada comando tiene su propio timer de TX. Si corresponde enviar, se envía sin esperar respuesta del comando anterior (incluso del mismo `cmd_id`). |
| **RX/timeout desacoplado** | El manejo de la respuesta de un comando es una línea independiente que no bloquea el siguiente TX. |
| **Separación de errores** | - **PortManager**: error de UART/DMA/timeout/recuperación. - **Driver**: respuesta inválida / datos corruptos. |
| **Reset de puerto** | Solo por decisión explícita del driver, vía retorno de `on_error` (`PORT_ACTION_RESET_PORT`). |
| **Loop principal** | `on_data_received`, liberación de buffer y lógica de `on_error` ocurren siempre en el loop principal, nunca en ISR. |
| **Buffers RX** | Ping-pong por comando. Flujo: DMA llena → PortManager entrega puntero → Driver procesa → Driver libera. Sin liberación forzada automática. |
| **Manejo de errores redundantes** | Se escribe `TIMEOUT` en el buffer **y** se llama a `on_error(cmd_id, PORT_ERROR_TIMEOUT)`. Se revisa al rediseñar la máquina de estados del paso 2. |
| **Contexto de ejecución** | Todo lo que no sea una ISR puro ocurre en el loop principal. |

### Estructura `port_cmd_t`

```c
typedef struct {
    uint8_t        cmd_id;           // opaco, definido por el driver
    const uint8_t *tx_frame;         // trama fija, en flash
    uint16_t       tx_len;
    uint16_t       expected_rx_len;  // longitud esperada por el driver
    uint32_t       period_ms;        // periodicidad de TX
    uint32_t       timeout_ms;       // tiempo máximo de espera
} port_cmd_t;
```

### Estructura `port_cmd_table_t`

```c
typedef struct {
    port_cmd_t cmds[PORT_MAX_CMDS];   // máximo 3 por driver
    uint8_t    cmd_count;             // 1 .. PORT_MAX_CMDS
} port_cmd_table_t;
```

### Estructura `uart_config_t`

```c
typedef struct {
    uint32_t baudrate;
    uint8_t  word_length;
    uint8_t  parity;
    uint8_t  stop_bits;
} uart_config_t;
```

### Estados `port_action_t`

```c
typedef enum {
    PORT_ACTION_CONTINUE,   // reanuda el loop normal
    PORT_ACTION_RESET_PORT  // driver decide resetear el puerto
} port_action_t;
```

---

## 5. Buffers RX

- **Esquema elegido:** **ping-pong por comando** (dos buffers por respuesta/comando).
- **Justificación:** carga estimada (5–6 sensores, 1–3 comandos c/u) y 640 KB de RAM; no hay presión que justifique una cola multibuffer genérica.
- Cada driver debe indicar `expected_rx_len` y `maxResponseSize` en `GET_CMD`.
- **Ownership:** DMA llena → PortManager entrega puntero → Driver procesa → Driver libera explícitamente.
- Migración a cola multibuffer queda documentada como evolución futura, condicionada a evidencia real.

---

## 6. Loop principal y mecanismo de espera

- **Fase 1:** polling puro de flags en el `while(1)`. Simplicidad de depuración priorizada.
- **Fase 2 (futura):** migración a `__WFI()` para reducir consumo, dormir el CPU cuando no hay flags pendientes, y despertar ante cualquier IRQ. Migración de bajo costo estructural.

---

## 7. GPDMA — asignación de canales

- Cada puerto UART tiene un canal GPDMA dedicado para TX y otro para RX (asignación **estática**, decidida en `INIT`).
- Se descarta la asignación dinámica: tamaño del FIFO del canal (8 vs 32 bytes) afecta ráfaga interna, no capacidad de transferir un buffer completo.
- A 9600 baudios el cuello de botella es la UART, no el FIFO del GPDMA.
- Con ~10-12 canales necesarios sobre 16 disponibles, no hay contención.

---

## 8. Decisiones cerradas (glosario rápido)

| Tema | Decisión |
|---|---|
| Estado hub | `WAIT`, con `SEND_CMD`/`LOAD_DATA` como transiciones |
| Timeout | Se escribe `TIMEOUT` en el buffer RX **y** se notifica vía `on_error` — redundancia pendiente de revisión |
| Colisión de timers | Atención secuencial con desfase, orden determinístico |
| GET_CMD | Ejecución única al inicio, sin repreguntas al driver |
| LOAD_DATA | Vía flag, procesado en loop principal, nunca en ISR |
| Buffers RX | Ping-pong por comando, ownership explícito |
| ISR de timer TX | Solo transmite, sin lógica de organización |
| Prioridad TX | Absoluta: se envía cuando corresponde, sin esperar respuesta |
| Timer de TX | Uno independiente por comando, no uno solo por puerto |
| `cmd_id` | Opaco para PortManager, definido y usado solo por el driver |
| Errores | Transporte → PortManager; contenido → Driver |
| Reset de puerto | Solo por decisión explícita del driver, vía `on_error` |
| Loop principal | Polling puro (fase 1), `WFI` como mejora futura opcional |
| Canales GPDMA | Asignación estática por puerto/dirección |
| MCU | STM32H563 (Nucleo H563ZI), GPDMA, 640 KB RAM |
| Filosofía | Diseñar para el caso real conocido → medir → agregar complejidad solo si se justifica por evidencia |


---

## 5. Soporte RS-485 (`PORT_485`) y Multi-Drop

- **Puerto físico dedicado (`PORT_485`):** `LPUART1` (`PB6` TX / `D1`, `PB7` RX / `D0` con `GPIO_PULLUP`, `PF12` / `D8` como `RS485_DE`, y `GPDMA1_Channel7` para RX). Los puertos `PORT_1`..`PORT_5` permanecen intactos en `PORT_MODE_RS232`.
- **Modos de transporte (`PortTransportMode_t`):**
  - `PORT_MODE_RS232`: modo estándar 1:1 (default).
  - `PORT_MODE_RS485_GPIO_DE`: afirma `DE=1` antes de `HAL_UART_Transmit_IT`, baja `DE=0` en `HAL_UART_TxCpltCallback` (`USART_ISR_TC`), limpia `RDR`/flags y arma RX DMA. Fuerza `DE=0` en `PORT_TIMEOUT`, `PORT_ERROR` y `PortManager_OnPause()`.
  - `PORT_MODE_RS485_RX_ONLY`: mantiene `DE=0` fijo y omite transmisiones (uso para streaming como `Partisol2025_Driver`).
- **Bus compartido (`PORT_485`, `PORT_485_2`, `PORT_485_3`):** `PortManager` arbitra el acceso a `hlpuart1` con guarda de turnaround de `30 ms`, excluyendo drivers sin direccionamiento (`Partisol`, `BAM1020`) o `continuous_rx`.
- **Hooks opcionales en `SensorDriver_t`:** `IsCommandEnabled`, `OnCommandError` y `GetTxData` (`NULL`-safe para todos los drivers).

---

## 6. Soporte USB Host CDC-ACM (`PORT_USB`)

- **Puerto lógico y capacidad:** `PORT_USB` (índice `8`, `TOTAL_PORTS = 10`).
- **Periférico y reloj:** `USB_DRD_FS` en modo Host Full-Speed (`PA11` DM / `PA12` DP) alimentado por `HSI48` con calibración automática `CRS` (`RCC_CRS_SYNC_SOURCE_USB`).
- **Pila USBX:** Azure RTOS USBX en modo cooperativo `UX_STANDALONE`, encapsulado en `UsbTransport` (`UsbTransport_Init()`, `UsbTransport_Process()`).
- **Abstracción de transporte (`PortTransportOps_t`):** `PortManager` selecciona `s_uartTransportOps` para puertos UART/RS-485 o `s_usbTransportOps` para `PORT_USB` configurado con `PortManager_ConfigureTransport(PORT_USB, PORT_MODE_USB_CDC, NULL, 0U)`.
- **Almacenamiento CSV:** Cuando `PORT_USB` está activo con un driver en `portConfiguration[]`, sus filas se encolan en `DataSecurity` bajo el fichero `P9_<MODELO>.csv` (p. ej. `P9_TH42C.csv`).

---

## 7. Soporte Ethernet TCP/UDP (`PORT_ETH`)

- **Puerto lógico y capacidad:** `PORT_ETH` (índice `9`, `TOTAL_PORTS = 10`).
- **Hardware y PHY:** Periférico `HAL_ETH` en modo RMII (`PA1`, `PA2`, `PA7`, `PC1`, `PC4`, `PC5`, `PG11`, `PG13`, `PB15`) + controlador PHY `lan8742` encapsulado en `EthTransport` (`EthTransport_Init()`, `EthTransport_ConfigureNet()`, `EthTransport_Process()`).
- **Abstracción de transporte (`PortTransportOps_t`):** `PortManager` selecciona `s_ethTransportOps` para `PORT_ETH` configurado con `PortManager_ConfigureTransport(PORT_ETH, PORT_MODE_ETH_TCP, NULL, 0U)` (o `PORT_MODE_ETH_UDP`) y `PortManager_ConfigureEthEndpoint(PORT_ETH, &ethEndpoint)` (`PortEthEndpoint_t` con `remoteIp`, `remotePort`, `localPort`).
- **Almacenamiento CSV:** Cuando `PORT_ETH` está activo con un driver en `portConfiguration[]`, sus filas se encolan en `DataSecurity` bajo el fichero `P10_<MODELO>.csv` (p. ej. `P10_TH42C.csv`).
