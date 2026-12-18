#ifndef UI_BUTTONS_H
#define UI_BUTTONS_H

#include "stm32h5xx_hal.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef UI_BTN_OK_PORT
#define UI_BTN_OK_PORT          GPIOF
#endif
#ifndef UI_BTN_OK_PIN
#define UI_BTN_OK_PIN           GPIO_PIN_13
#endif

#ifndef UI_BTN_BACK_PORT
#define UI_BTN_BACK_PORT        GPIOF
#endif
#ifndef UI_BTN_BACK_PIN
#define UI_BTN_BACK_PIN         GPIO_PIN_14
#endif

#ifndef UI_BTN_HOME_PORT
#define UI_BTN_HOME_PORT        GPIOF
#endif
#ifndef UI_BTN_HOME_PIN
#define UI_BTN_HOME_PIN         GPIO_PIN_15
#endif

#ifndef UI_BTN_NEXT_PORT
#define UI_BTN_NEXT_PORT        GPIOE
#endif
#ifndef UI_BTN_NEXT_PIN
#define UI_BTN_NEXT_PIN         GPIO_PIN_9
#endif

#ifndef UI_BTN_ACTIVE_STATE
#define UI_BTN_ACTIVE_STATE     GPIO_PIN_RESET
#endif

#ifndef UI_BTN_DEBOUNCE_MS
#define UI_BTN_DEBOUNCE_MS      30U
#endif
#ifndef UI_BTN_REPEAT_DELAY_MS
#define UI_BTN_REPEAT_DELAY_MS  450U
#endif
#ifndef UI_BTN_REPEAT_PERIOD_MS
#define UI_BTN_REPEAT_PERIOD_MS 120U
#endif
#ifndef UI_BTN_EVENT_QUEUE_SIZE
#define UI_BTN_EVENT_QUEUE_SIZE 16U
#endif

typedef enum
{
    UI_BTN_NONE = 0,
    UI_BTN_OK,
    UI_BTN_BACK,
    UI_BTN_HOME,
    UI_BTN_NEXT
} UiButtonId_t;

/**
 * @brief Inicializa los 4 pines GPIO de navegación con pull-up interno,
 *        el estado interno de debounce y la cola FIFO de eventos.
 */
void UiButtons_Init(void);

/**
 * @brief Sondea de forma no bloqueante los 4 botones con debounce (30 ms)
 *        y auto-repeat en UP/DOWN (450 ms inicial, 120 ms periódico).
 */
void UiButtons_Process(void);

/**
 * @brief Extrae el siguiente evento discreto de la cola FIFO.
 * @return Identificador del botón pulsado o UI_BTN_NONE si la cola está vacía.
 */
UiButtonId_t UiButtons_PollEvent(void);

/**
 * @brief Consulta el estado estable actual (post-debounce) de un botón.
 * @param btn Identificador del botón (UI_BTN_OK..UI_BTN_DOWN).
 * @return true si el botón está pulsado de forma estable; false en caso contrario.
 */
bool UiButtons_IsPressed(UiButtonId_t btn);

/**
 * @brief Devuelve el número de eventos descartados por desbordamiento de la cola FIFO.
 * @return Contador acumulado de overflows desde UiButtons_Init().
 */
uint32_t UiButtons_GetOverflowCount(void);

#ifdef __cplusplus
}
#endif

#endif /* UI_BUTTONS_H */
