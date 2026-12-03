# Roadmap

Proyección de expansión y próximas fases del proyecto **DATALOGGER**.

---

## 1. Conectividad actual (validado)

| Interfaz | Estado | Comentario |
| :--- | :---: | :--- |
| 5 × RS-232 (UART) | ✅ | 5 puertos con DMA; `PORT_5` validado con Thermo 42C. |
| microSD (SPI1 + FatFs) | ✅ | Escritura en lote, auto-pause y hot-plug seguros. |
| RTC DS3231 (I2C1) | ✅ | Hora cacheada, resync cada hora. |
| Console USART3 (ST-Link VCP) | ✅ | 115200 8N1, telemetría y control. |

---

## 2. Próximas fases (planificado)

### Fase A — Expansión de sensores UART

| Componente | Prioridad | Descripción |
| :--- | :---: | :--- |
| **RS-485** | 🟡 Próxima | Transceptor externo + control de dirección; compartición de UART por multi-drop. |
| **Sensores analógicos (ADC)** | 🟡 Próxima | Expansión por ADC interno de H563; hasta 3 canales adicionales. |
| **Módulo WiFi / LoRa** | 🟠 Futuro | Comunicación punto-a-punto o malla; expansión por SPI o UART secundaria. |

### Fase B — Nuevas familias de sensores

| Sensor | Estado | Comentario |
| :--- | :---: | :--- |
| Thermo 48C (CO) | 🔶 Integración | Parche menor en `ThermoDriver.c` para activar comando `co`. |
| Thermo 49C/49I (O₃) | 🔶 Integración | Igual que 48C; ya tiene estructura soportada. |
| Thermo 43C (SO₂) | ✅ Validado | Ya compilado y testado en hardware. |

### Fase C — Interfaces de comunicación no serie

| Interfaz | Estado | Próximos pasos |
| :--- | :---: | :--- |
| **USB Device (CDC/MSC)** | 🟠 Futuro | Clase CDC para telemetría en tiempo real; MSC para exportación de logs. |
| **Ethernet (LwIP)** | 🔭 Planned | Stack TCP/IP para envío remoto de logs o control web. |
| **SDI-12** | 🔭 Planned | Interfaz single-wire a 1200 baudios; nuevo driver UART. |

### Fase D — Mejora de infraestructura

| Mejora | Estado | Comentario |
| :--- | :---: | :--- |
| **RTOS (FreeRTOS)** | 🔭 Planned | Migración opcional para escalar a más sensores; no cambia lógica actual. |
| **Buffers RX multibuffer** | 🔭 Planned | Si evidencian contención real en campo, migración de ping-pong a cola genérica. |
| **Prioridad de procesamiento entre comandos** | 🔭 Planned | Definición de cola de eventos en el loop principal. |
| **Modo bajo consumo (WFI)** | 🔭 Planned | `Fase 2` del loop principal; dormir CPU cuando no hay flags pendientes. |

---

## 3. Roadmap visual

```mermaid
gantt
    title Roadmap DATALOGGER
    dateFormat  YYYY
    axisFormat  %y
    excludes    weekends

    section Validado (2026)
    5×UART + microSD          :a1, 2026, 12
    RTC DS3231                :a2, after a1

    section Expansión (2027)
    RS-485 + dirección        :b1, 2027, 3
    Sensores ADC              :b2, after b1
    WiFi / LoRa (SPI/UART)    :b3, after b2

    section Nuevos sensores (2027)
    Thermo 48C/49C activación :c1, 2027, 2
    USB Device (CDC/MSC)      :d1, after c1
    Ethernet (LwIP)           :d2, after d1

    section Mejora infraestructura (2027-28)
    RTOS / FreeRTOS         :e1, 2027, 4
    Buffers multibuffer      :e2, after e1
    Modo WFI (bajo consumo)   :e3, after e2
```

---

## 4. Prioridades inmediatas (próximos 2 sprints)

| # | Tarea | Dependencia | Estimación |
| :--- | :--- | :---: | :---: |
| 1 | Activar comando `co` en Thermo 48C/49C | Parche en `ThermoDriver.c` + cabeceras CSV | 2 h |
| 2 | Integrar RS-485 con multi-drop UART | Nuevas funciones en `PortManager`; transceptor externo | 4 h |
| 3 | Validar auto-pause + extracción en caliente con 2 sensores | Test en hardware con Thermo 42C + 43C simultáneos | 3 h |
| 4 | Documentar contrato `Driver ↔ PortManager` (actualizar `docs/`) | Revisar `on_error` y `on_data_received` signatures | 2 h |

> El orden de ejecución respeta la filosofía: **diseñar para el caso real conocido → medir → agregar complejidad solo si se justifica**.

---

## 5. Meta a largo plazo

- **Plataforma multi-sensor:** capacidad de leer simultáneamente Thermo, analógicos, RS-485 y,
  en un futuro, Ethernet/WiFi.
- **Gateways:** el mismo firmware puede correr en diferentes hardware (Nucleo, STM32H7, etc.)
  gracias a la separación HAL/BSP.
- **Compatible con CI:** scripts `hil_loop.ps1` preparados para integración continua (compilar,
  flashear, testear y capturar logs en un solo comando).
- **Sin dependencias externas:** todo el código (firmware + scripts + docs) vive en este repositorio;
  no requiere herramientas propietarias más allá de CubeIDE y STM32CubeProgrammer.

---

## 6. Filosofía del roadmap

> **"Diseñar para el caso real conocido → medir → agregar complejidad solo si se justifica por evidencia."**

- Cada nueva funcionalidad se justifica con un caso de uso medido o un requisito de campo.
- Las decisiones de arquitectura (bare-metal, memoria estática, sin RTOS) se mantienen mientras
  no sean un cuello de botella comprobado.
- Los cambios se documentan en `docs/` y se reflejan en el `README.md` y los logs `hil_*.log`.
