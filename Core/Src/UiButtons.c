#include "UiButtons.h"

#include <string.h>

#define UI_BTN_COUNT 4U

typedef struct
{
    UiButtonId_t id;
    GPIO_TypeDef *port;
    uint16_t pin;
    bool allowRepeat;
} UiButtonHw_t;

typedef struct
{
    bool lastRawPressed;
    bool stablePressed;
    bool repeatActive;
    uint32_t debounceStartTick;
    uint32_t repeatTick;
} UiButtonState_t;

typedef struct
{
    UiButtonId_t items[UI_BTN_EVENT_QUEUE_SIZE];
    uint8_t head;
    uint8_t tail;
    uint8_t count;
    uint32_t overflowCount;
} UiButtonQueue_t;

static const UiButtonHw_t s_btnHw[UI_BTN_COUNT] =
{
    { UI_BTN_OK,   UI_BTN_OK_PORT,   UI_BTN_OK_PIN,   false },
    { UI_BTN_BACK, UI_BTN_BACK_PORT, UI_BTN_BACK_PIN, false },
    { UI_BTN_HOME, UI_BTN_HOME_PORT, UI_BTN_HOME_PIN, false },
    { UI_BTN_NEXT, UI_BTN_NEXT_PORT, UI_BTN_NEXT_PIN, true  }
};

static UiButtonState_t s_btnState[UI_BTN_COUNT];
static UiButtonQueue_t s_eventQueue;
static bool s_initialized = false;

static void UiButtons_EnablePortClock(const GPIO_TypeDef *port)
{
    if (port == GPIOA)
    {
        __HAL_RCC_GPIOA_CLK_ENABLE();
    }
    else if (port == GPIOB)
    {
        __HAL_RCC_GPIOB_CLK_ENABLE();
    }
    else if (port == GPIOC)
    {
        __HAL_RCC_GPIOC_CLK_ENABLE();
    }
    else if (port == GPIOD)
    {
        __HAL_RCC_GPIOD_CLK_ENABLE();
    }
    else if (port == GPIOE)
    {
        __HAL_RCC_GPIOE_CLK_ENABLE();
    }
    else if (port == GPIOF)
    {
        __HAL_RCC_GPIOF_CLK_ENABLE();
    }
    else if (port == GPIOG)
    {
        __HAL_RCC_GPIOG_CLK_ENABLE();
    }
}

static void UiButtons_Enqueue(UiButtonId_t btn)
{
    if (btn == UI_BTN_NONE)
    {
        return;
    }

    if (s_eventQueue.count >= UI_BTN_EVENT_QUEUE_SIZE)
    {
        s_eventQueue.overflowCount++;
        return;
    }

    s_eventQueue.items[s_eventQueue.tail] = btn;
    s_eventQueue.tail = (uint8_t)((s_eventQueue.tail + 1U) % UI_BTN_EVENT_QUEUE_SIZE);
    s_eventQueue.count++;
}

void UiButtons_Init(void)
{
    GPIO_InitTypeDef gpioInit = {0};

    memset(s_btnState, 0, sizeof(s_btnState));
    memset(&s_eventQueue, 0, sizeof(s_eventQueue));

    for (uint8_t i = 0U; i < UI_BTN_COUNT; i++)
    {
        UiButtons_EnablePortClock(s_btnHw[i].port);

        gpioInit.Pin = s_btnHw[i].pin;
        gpioInit.Mode = GPIO_MODE_INPUT;
        gpioInit.Pull = GPIO_PULLUP;
        gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
        HAL_GPIO_Init(s_btnHw[i].port, &gpioInit);
    }

    s_initialized = true;
}

void UiButtons_Process(void)
{
    if (!s_initialized)
    {
        return;
    }

    const uint32_t now = HAL_GetTick();

    for (uint8_t i = 0U; i < UI_BTN_COUNT; i++)
    {
        const UiButtonHw_t *hw = &s_btnHw[i];
        UiButtonState_t *st = &s_btnState[i];
        const bool rawPressed = (HAL_GPIO_ReadPin(hw->port, hw->pin) == UI_BTN_ACTIVE_STATE);

        if (rawPressed != st->lastRawPressed)
        {
            st->lastRawPressed = rawPressed;
            st->debounceStartTick = now;
        }
        else if ((rawPressed != st->stablePressed) &&
                 ((uint32_t)(now - st->debounceStartTick) >= UI_BTN_DEBOUNCE_MS))
        {
            st->stablePressed = rawPressed;
            if (st->stablePressed)
            {
                UiButtons_Enqueue(hw->id);
                st->repeatActive = false;
                st->repeatTick = now;
            }
            else
            {
                st->repeatActive = false;
            }
        }

        if (st->stablePressed && hw->allowRepeat)
        {
            const uint32_t threshold = st->repeatActive
                                           ? UI_BTN_REPEAT_PERIOD_MS
                                           : UI_BTN_REPEAT_DELAY_MS;

            if ((uint32_t)(now - st->repeatTick) >= threshold)
            {
                st->repeatActive = true;
                st->repeatTick = now;
                UiButtons_Enqueue(hw->id);
            }
        }
    }
}

UiButtonId_t UiButtons_PollEvent(void)
{
    if (s_eventQueue.count == 0U)
    {
        return UI_BTN_NONE;
    }

    const UiButtonId_t btn = s_eventQueue.items[s_eventQueue.head];
    s_eventQueue.head = (uint8_t)((s_eventQueue.head + 1U) % UI_BTN_EVENT_QUEUE_SIZE);
    s_eventQueue.count--;
    return btn;
}

bool UiButtons_IsPressed(UiButtonId_t btn)
{
    if ((btn < UI_BTN_OK) || (btn > UI_BTN_NEXT))
    {
        return false;
    }

    return s_btnState[(uint8_t)(btn - UI_BTN_OK)].stablePressed;
}

uint32_t UiButtons_GetOverflowCount(void)
{
    return s_eventQueue.overflowCount;
}
