#include "Ssd1315Oled.h"

#include <stdio.h>
#include <string.h>

/* =========================================================
 * Constantes de hardware SSD1315 / SSD1306
 * ========================================================= */

#define SSD1315_ADDR_PRIMARY      0x78U /* 0x3C << 1 */
#define SSD1315_ADDR_SECONDARY    0x7AU /* 0x3D << 1 */

#define SSD1315_CTRL_CMD          0x00U
#define SSD1315_CTRL_DATA         0x40U

#define SSD1315_PROBE_TIMEOUT_MS  5U
#define SSD1315_I2C_TIMEOUT_MS    10U
#define SSD1315_MAX_RUNTIME_ERRS    3U
#define SSD1315_REPROBE_PERIOD_MS   5000U
#define SSD1315_I2C_RECOVER_PERIOD_MS 5000U

#define SSD1315_FB_SIZE             (SSD1315_WIDTH * SSD1315_PAGES)

/* =========================================================
 * Estado estático del driver (cero asignación dinámica)
 * ========================================================= */

static I2C_HandleTypeDef *s_hi2c = NULL;
static uint16_t s_addr = 0U;
static bool s_present = false;
static uint8_t s_errCount = 0U;
static uint8_t s_dirtyPages = 0U;
static uint32_t s_lastReprobeTick = 0U;
static uint32_t s_lastRecoverTick = 0U;
static bool s_recoverAttempted = false;

static uint8_t s_fb[SSD1315_FB_SIZE];

/* =========================================================
 * Fuente bitmap 5x7 ASCII (0x20..0x7E) en .rodata
 * ========================================================= */

static const uint8_t s_font5x7[95][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, /* 0x20 ' ' */
    {0x00, 0x00, 0x5F, 0x00, 0x00}, /* 0x21 '!' */
    {0x00, 0x07, 0x00, 0x07, 0x00}, /* 0x22 '"' */
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, /* 0x23 '#' */
    {0x24, 0x2A, 0x7F, 0x2A, 0x12}, /* 0x24 '$' */
    {0x23, 0x13, 0x08, 0x64, 0x62}, /* 0x25 '%' */
    {0x36, 0x49, 0x55, 0x22, 0x50}, /* 0x26 '&' */
    {0x00, 0x05, 0x03, 0x00, 0x00}, /* 0x27 ''' */
    {0x00, 0x1C, 0x22, 0x41, 0x00}, /* 0x28 '(' */
    {0x00, 0x41, 0x22, 0x1C, 0x00}, /* 0x29 ')' */
    {0x14, 0x08, 0x3E, 0x08, 0x14}, /* 0x2A '*' */
    {0x08, 0x08, 0x3E, 0x08, 0x08}, /* 0x2B '+' */
    {0x00, 0x50, 0x30, 0x00, 0x00}, /* 0x2C ',' */
    {0x08, 0x08, 0x08, 0x08, 0x08}, /* 0x2D '-' */
    {0x00, 0x60, 0x60, 0x00, 0x00}, /* 0x2E '.' */
    {0x20, 0x10, 0x08, 0x04, 0x02}, /* 0x2F '/' */
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, /* 0x30 '0' */
    {0x00, 0x42, 0x7F, 0x40, 0x00}, /* 0x31 '1' */
    {0x42, 0x61, 0x51, 0x49, 0x46}, /* 0x32 '2' */
    {0x21, 0x41, 0x45, 0x4B, 0x31}, /* 0x33 '3' */
    {0x18, 0x14, 0x12, 0x7F, 0x10}, /* 0x34 '4' */
    {0x27, 0x45, 0x45, 0x45, 0x39}, /* 0x35 '5' */
    {0x3C, 0x4A, 0x49, 0x49, 0x30}, /* 0x36 '6' */
    {0x01, 0x71, 0x09, 0x05, 0x03}, /* 0x37 '7' */
    {0x36, 0x49, 0x49, 0x49, 0x36}, /* 0x38 '8' */
    {0x06, 0x49, 0x49, 0x29, 0x1E}, /* 0x39 '9' */
    {0x00, 0x36, 0x36, 0x00, 0x00}, /* 0x3A ':' */
    {0x00, 0x56, 0x36, 0x00, 0x00}, /* 0x3B ';' */
    {0x08, 0x14, 0x22, 0x41, 0x00}, /* 0x3C '<' */
    {0x14, 0x14, 0x14, 0x14, 0x14}, /* 0x3D '=' */
    {0x00, 0x41, 0x22, 0x14, 0x08}, /* 0x3E '>' */
    {0x02, 0x01, 0x51, 0x09, 0x06}, /* 0x3F '?' */
    {0x32, 0x49, 0x79, 0x41, 0x3E}, /* 0x40 '@' */
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, /* 0x41 'A' */
    {0x7F, 0x49, 0x49, 0x49, 0x36}, /* 0x42 'B' */
    {0x3E, 0x41, 0x41, 0x41, 0x22}, /* 0x43 'C' */
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, /* 0x44 'D' */
    {0x7F, 0x49, 0x49, 0x49, 0x41}, /* 0x45 'E' */
    {0x7F, 0x09, 0x09, 0x09, 0x01}, /* 0x46 'F' */
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, /* 0x47 'G' */
    {0x7F, 0x08, 0x08, 0x08, 0x7F}, /* 0x48 'H' */
    {0x00, 0x41, 0x7F, 0x41, 0x00}, /* 0x49 'I' */
    {0x20, 0x40, 0x41, 0x3F, 0x01}, /* 0x4A 'J' */
    {0x7F, 0x08, 0x14, 0x22, 0x41}, /* 0x4B 'K' */
    {0x7F, 0x40, 0x40, 0x40, 0x40}, /* 0x4C 'L' */
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, /* 0x4D 'M' */
    {0x7F, 0x04, 0x08, 0x10, 0x7F}, /* 0x4E 'N' */
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, /* 0x4F 'O' */
    {0x7F, 0x09, 0x09, 0x09, 0x06}, /* 0x50 'P' */
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, /* 0x51 'Q' */
    {0x7F, 0x09, 0x19, 0x29, 0x46}, /* 0x52 'R' */
    {0x46, 0x49, 0x49, 0x49, 0x31}, /* 0x53 'S' */
    {0x01, 0x01, 0x7F, 0x01, 0x01}, /* 0x54 'T' */
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, /* 0x55 'U' */
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, /* 0x56 'V' */
    {0x3F, 0x40, 0x38, 0x40, 0x3F}, /* 0x57 'W' */
    {0x63, 0x14, 0x08, 0x14, 0x63}, /* 0x58 'X' */
    {0x07, 0x08, 0x70, 0x08, 0x07}, /* 0x59 'Y' */
    {0x61, 0x51, 0x49, 0x45, 0x43}, /* 0x5A 'Z' */
    {0x00, 0x7F, 0x41, 0x41, 0x00}, /* 0x5B '[' */
    {0x02, 0x04, 0x08, 0x10, 0x20}, /* 0x5C '\' */
    {0x00, 0x41, 0x41, 0x7F, 0x00}, /* 0x5D ']' */
    {0x04, 0x02, 0x01, 0x02, 0x04}, /* 0x5E '^' */
    {0x40, 0x40, 0x40, 0x40, 0x40}, /* 0x5F '_' */
    {0x00, 0x01, 0x02, 0x04, 0x00}, /* 0x60 '`' */
    {0x20, 0x54, 0x54, 0x54, 0x78}, /* 0x61 'a' */
    {0x7F, 0x48, 0x44, 0x44, 0x38}, /* 0x62 'b' */
    {0x38, 0x44, 0x44, 0x44, 0x20}, /* 0x63 'c' */
    {0x38, 0x44, 0x44, 0x48, 0x7F}, /* 0x64 'd' */
    {0x38, 0x54, 0x54, 0x54, 0x18}, /* 0x65 'e' */
    {0x08, 0x7E, 0x09, 0x01, 0x02}, /* 0x66 'f' */
    {0x0C, 0x52, 0x52, 0x52, 0x3E}, /* 0x67 'g' */
    {0x7F, 0x08, 0x04, 0x04, 0x78}, /* 0x68 'h' */
    {0x00, 0x44, 0x7D, 0x40, 0x00}, /* 0x69 'i' */
    {0x20, 0x40, 0x44, 0x3D, 0x00}, /* 0x6A 'j' */
    {0x7F, 0x10, 0x28, 0x44, 0x00}, /* 0x6B 'k' */
    {0x00, 0x41, 0x7F, 0x40, 0x00}, /* 0x6C 'l' */
    {0x7C, 0x04, 0x18, 0x04, 0x78}, /* 0x6D 'm' */
    {0x7C, 0x08, 0x04, 0x04, 0x78}, /* 0x6E 'n' */
    {0x38, 0x44, 0x44, 0x44, 0x38}, /* 0x6F 'o' */
    {0x7C, 0x14, 0x14, 0x14, 0x08}, /* 0x70 'p' */
    {0x08, 0x14, 0x14, 0x18, 0x7C}, /* 0x71 'q' */
    {0x7C, 0x08, 0x04, 0x04, 0x08}, /* 0x72 'r' */
    {0x48, 0x54, 0x54, 0x54, 0x20}, /* 0x73 's' */
    {0x04, 0x3F, 0x44, 0x40, 0x20}, /* 0x74 't' */
    {0x3C, 0x40, 0x40, 0x20, 0x7C}, /* 0x75 'u' */
    {0x1C, 0x20, 0x40, 0x20, 0x1C}, /* 0x76 'v' */
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, /* 0x77 'w' */
    {0x44, 0x28, 0x10, 0x28, 0x44}, /* 0x78 'x' */
    {0x0C, 0x50, 0x50, 0x50, 0x3C}, /* 0x79 'y' */
    {0x44, 0x64, 0x54, 0x4C, 0x44}, /* 0x7A 'z' */
    {0x00, 0x08, 0x36, 0x41, 0x00}, /* 0x7B '{' */
    {0x00, 0x00, 0x7F, 0x00, 0x00}, /* 0x7C '|' */
    {0x00, 0x41, 0x36, 0x08, 0x00}, /* 0x7D '}' */
    {0x10, 0x08, 0x08, 0x10, 0x08}  /* 0x7E '~' */
};

/* =========================================================
 * Helpers internos
 * ========================================================= */

static bool Ssd1315_TryRecoverI2c(void)
{
    if (s_hi2c == NULL)
    {
        return false;
    }

    /* Rate-limit recovery on the I2C1 bus shared with DS3231. */
    uint32_t now = HAL_GetTick();
    if (s_recoverAttempted && ((now - s_lastRecoverTick) < SSD1315_I2C_RECOVER_PERIOD_MS))
    {
        return false;
    }

    s_recoverAttempted = true;
    s_lastRecoverTick = now;

    (void)HAL_I2C_DeInit(s_hi2c);
    if (HAL_I2C_Init(s_hi2c) != HAL_OK)
    {
        printf("[OLED] I2C1 recover failed\r\n");
        return false;
    }
    (void)HAL_I2CEx_ConfigAnalogFilter(s_hi2c, I2C_ANALOGFILTER_ENABLE);
    (void)HAL_I2CEx_ConfigDigitalFilter(s_hi2c, 0U);

    printf("[OLED] I2C1 recovered\r\n");
    return (HAL_I2C_GetState(s_hi2c) == HAL_I2C_STATE_READY);
}

static bool Ssd1315_ProbeAddress(uint16_t *outAddr)
{
    static const uint16_t candidates[2] = {
        SSD1315_ADDR_PRIMARY,
        SSD1315_ADDR_SECONDARY
    };

    if ((s_hi2c == NULL) || (outAddr == NULL))
    {
        return false;
    }

    if (HAL_I2C_GetState(s_hi2c) != HAL_I2C_STATE_READY)
    {
        if (!Ssd1315_TryRecoverI2c())
        {
            return false;
        }
    }

    for (uint8_t i = 0U; i < 2U; i++)
    {
        if (HAL_I2C_IsDeviceReady(s_hi2c, candidates[i], 1U, SSD1315_PROBE_TIMEOUT_MS) == HAL_OK)
        {
            *outAddr = candidates[i];
            return true;
        }
    }

    return false;
}

static bool Ssd1315_SendInitSequence(void)
{
    static uint8_t initCmds[] = {
        0xAEU,        /* Display OFF */
        0xD5U, 0x80U, /* Display clock divide / osc freq */
        0xA8U, 0x3FU, /* Multiplex ratio = 63 (64 filas) */
        0xD3U, 0x00U, /* Display offset = 0 */
        0x40U,        /* Display start line = 0 */
        0x8DU, 0x14U, /* Charge pump ON */
        0x20U, 0x02U, /* Page addressing mode */
        0xA1U,        /* Segment remap (col 127 -> SEG0) */
        0xC8U,        /* COM scan direction remapped */
        0xDAU, 0x12U, /* COM pins hardware config (128x64) */
        0x81U, 0xCFU, /* Contrast control */
        0xD9U, 0xF1U, /* Pre-charge period */
        0xDBU, 0x40U, /* VCOMH deselect level */
        0xA4U,        /* Resume to RAM content */
        0xA6U,        /* Normal display (non-inverted) */
        0x2EU,        /* Deactivate scroll */
        0xAFU         /* Display ON */
    };

    if ((s_hi2c == NULL) || (s_addr == 0U))
    {
        return false;
    }

    return (HAL_I2C_Mem_Write(s_hi2c,
                              s_addr,
                              SSD1315_CTRL_CMD,
                              I2C_MEMADD_SIZE_8BIT,
                              initCmds,
                              (uint16_t)sizeof(initCmds),
                              SSD1315_I2C_TIMEOUT_MS) == HAL_OK);
}

static bool Ssd1315_WritePage(uint8_t page)
{
    uint8_t pageCmd[3];

    if ((s_hi2c == NULL) || (page >= SSD1315_PAGES))
    {
        return false;
    }

    pageCmd[0] = (uint8_t)(0xB0U | page);
    pageCmd[1] = 0x00U;
    pageCmd[2] = 0x10U;

    if (HAL_I2C_Mem_Write(s_hi2c,
                          s_addr,
                          SSD1315_CTRL_CMD,
                          I2C_MEMADD_SIZE_8BIT,
                          pageCmd,
                          (uint16_t)sizeof(pageCmd),
                          SSD1315_I2C_TIMEOUT_MS) != HAL_OK)
    {
        return false;
    }

    if (HAL_I2C_Mem_Write(s_hi2c,
                          s_addr,
                          SSD1315_CTRL_DATA,
                          I2C_MEMADD_SIZE_8BIT,
                          &s_fb[(uint16_t)page * SSD1315_WIDTH],
                          SSD1315_WIDTH,
                          SSD1315_I2C_TIMEOUT_MS) != HAL_OK)
    {
        return false;
    }

    return true;
}

/* =========================================================
 * API pública
 * ========================================================= */

bool Ssd1315_Init(I2C_HandleTypeDef *hi2c)
{
    uint16_t detectedAddr = 0U;

    s_hi2c = hi2c;
    s_addr = 0U;
    s_present = false;
    s_errCount = 0U;
    s_dirtyPages = 0U;
    s_lastReprobeTick = HAL_GetTick();
    s_lastRecoverTick = 0U;
    s_recoverAttempted = false;
    memset(s_fb, 0, sizeof(s_fb));

    if (!Ssd1315_ProbeAddress(&detectedAddr))
    {
        printf("[OLED] not detected\r\n");
        return false;
    }

    s_addr = detectedAddr;
    if (!Ssd1315_SendInitSequence())
    {
        s_addr = 0U;
        printf("[OLED] not detected\r\n");
        return false;
    }

    s_present = true;
    Ssd1315_Clear();

    printf("[OLED] ready addr=0x%02X\r\n", (unsigned int)s_addr);
    return true;
}

bool Ssd1315_IsPresent(void)
{
    return s_present;
}

void Ssd1315_Clear(void)
{
    memset(s_fb, 0, sizeof(s_fb));
    s_dirtyPages = 0xFFU;
}

void Ssd1315_DrawPixel(uint8_t x, uint8_t y, bool on)
{
    if ((x >= SSD1315_WIDTH) || (y >= SSD1315_HEIGHT))
    {
        return;
    }

    uint8_t page = (uint8_t)(y >> 3U);
    uint8_t bitMask = (uint8_t)(1U << (y & 0x07U));
    uint16_t idx = (uint16_t)((uint16_t)page * SSD1315_WIDTH + x);

    if (on)
    {
        s_fb[idx] |= bitMask;
    }
    else
    {
        s_fb[idx] &= (uint8_t)(~bitMask);
    }

    s_dirtyPages |= (uint8_t)(1U << page);
}

void Ssd1315_DrawRect(uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool on)
{
    if ((w == 0U) || (h == 0U) || (x >= SSD1315_WIDTH) || (y >= SSD1315_HEIGHT))
    {
        return;
    }

    uint16_t xEnd = (uint16_t)x + (uint16_t)w - 1U;
    uint16_t yEnd = (uint16_t)y + (uint16_t)h - 1U;

    for (uint16_t px = x; px <= xEnd && px < SSD1315_WIDTH; px++)
    {
        Ssd1315_DrawPixel((uint8_t)px, y, on);
        if (yEnd < SSD1315_HEIGHT)
        {
            Ssd1315_DrawPixel((uint8_t)px, (uint8_t)yEnd, on);
        }
    }

    for (uint16_t py = y; py <= yEnd && py < SSD1315_HEIGHT; py++)
    {
        Ssd1315_DrawPixel(x, (uint8_t)py, on);
        if (xEnd < SSD1315_WIDTH)
        {
            Ssd1315_DrawPixel((uint8_t)xEnd, (uint8_t)py, on);
        }
    }
}

void Ssd1315_FillRect(uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool on)
{
    if ((w == 0U) || (h == 0U) || (x >= SSD1315_WIDTH) || (y >= SSD1315_HEIGHT))
    {
        return;
    }

    uint16_t xEnd = (uint16_t)x + (uint16_t)w;
    uint16_t yEnd = (uint16_t)y + (uint16_t)h;

    if (xEnd > SSD1315_WIDTH)
    {
        xEnd = SSD1315_WIDTH;
    }
    if (yEnd > SSD1315_HEIGHT)
    {
        yEnd = SSD1315_HEIGHT;
    }

    for (uint16_t py = y; py < yEnd; py++)
    {
        for (uint16_t px = x; px < xEnd; px++)
        {
            Ssd1315_DrawPixel((uint8_t)px, (uint8_t)py, on);
        }
    }
}

void Ssd1315_DrawChar(uint8_t x, uint8_t y, char c, bool inverted)
{
    uint8_t uc = (uint8_t)c;
    uint8_t glyphIdx = ((uc >= 0x20U) && (uc <= 0x7EU)) ? (uint8_t)(uc - 0x20U) : 0U;

    for (uint8_t col = 0U; col < 6U; col++)
    {
        uint16_t px = (uint16_t)x + (uint16_t)col;
        if (px >= SSD1315_WIDTH)
        {
            break;
        }

        uint8_t colBits = (col < 5U) ? s_font5x7[glyphIdx][col] : 0x00U;
        for (uint8_t row = 0U; row < 8U; row++)
        {
            uint16_t py = (uint16_t)y + (uint16_t)row;
            if (py >= SSD1315_HEIGHT)
            {
                break;
            }

            bool on = (row < 7U) ? ((colBits & (uint8_t)(1U << row)) != 0U) : false;
            if (inverted)
            {
                on = !on;
            }
            Ssd1315_DrawPixel((uint8_t)px, (uint8_t)py, on);
        }
    }
}

void Ssd1315_DrawText(uint8_t x, uint8_t y, const char *str, bool inverted)
{
    if (str == NULL)
    {
        return;
    }

    uint16_t cursorX = x;
    uint16_t cursorY = y;

    while (*str != '\0')
    {
        if (*str == '\n')
        {
            cursorX = x;
            cursorY += 8U;
            str++;
            continue;
        }

        if ((cursorX < SSD1315_WIDTH) && (cursorY < SSD1315_HEIGHT))
        {
            Ssd1315_DrawChar((uint8_t)cursorX, (uint8_t)cursorY, *str, inverted);
        }
        cursorX += 6U;
        str++;
    }
}

void Ssd1315_FlushStep(void)
{
    if (s_hi2c == NULL)
    {
        return;
    }

    if (!s_present)
    {
        uint32_t now = HAL_GetTick();
        if ((now - s_lastReprobeTick) >= SSD1315_REPROBE_PERIOD_MS)
        {
            uint16_t reprobeAddr = 0U;
            s_lastReprobeTick = now;
            if (Ssd1315_ProbeAddress(&reprobeAddr))
            {
                s_addr = reprobeAddr;
                if (Ssd1315_SendInitSequence())
                {
                    s_present = true;
                    s_errCount = 0U;
                    s_dirtyPages = 0xFFU;
                    printf("[OLED] reconnected addr=0x%02X\r\n", (unsigned int)s_addr);
                }
            }
        }
        return;
    }

    if (s_dirtyPages == 0U)
    {
        return;
    }

    if (HAL_I2C_GetState(s_hi2c) != HAL_I2C_STATE_READY)
    {
        if (!Ssd1315_TryRecoverI2c())
        {
            return;
        }
    }

    for (uint8_t page = 0U; page < SSD1315_PAGES; page++)
    {
        if ((s_dirtyPages & (uint8_t)(1U << page)) != 0U)
        {
            if (Ssd1315_WritePage(page))
            {
                s_errCount = 0U;
                s_dirtyPages &= (uint8_t)(~(1U << page));
            }
            else
            {
                s_errCount++;
                if (s_errCount >= SSD1315_MAX_RUNTIME_ERRS)
                {
                    s_present = false;
                    s_lastReprobeTick = HAL_GetTick();
                    printf("[OLED] offline (I2C err x%u)\r\n", (unsigned int)s_errCount);
                    (void)Ssd1315_TryRecoverI2c();
                }
            }
            break;
        }
    }
}
