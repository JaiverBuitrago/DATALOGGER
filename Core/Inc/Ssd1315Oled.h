#ifndef SSD1315_OLED_H
#define SSD1315_OLED_H

#include "stm32h5xx_hal.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SSD1315_WIDTH   128U
#define SSD1315_HEIGHT  64U
#define SSD1315_PAGES   8U

/**
 * @brief Detecta e inicializa la pantalla OLED SSD1315/SSD1306 en el bus I2C indicado.
 * @param hi2c Handle del periférico I2C (p. ej. &hi2c1 compartido con DS3231).
 * @return true si la OLED fue detectada e inicializada; false si no está presente.
 */
bool Ssd1315_Init(I2C_HandleTypeDef *hi2c);

/**
 * @brief Indica si la pantalla OLED está detectada y operativa.
 */
bool Ssd1315_IsPresent(void);

/**
 * @brief Limpia el framebuffer completo y marca todas las páginas como sucias.
 */
void Ssd1315_Clear(void);

/**
 * @brief Dibuja o borra un píxel en (x, y) dentro del framebuffer 128x64.
 */
void Ssd1315_DrawPixel(uint8_t x, uint8_t y, bool on);

/**
 * @brief Dibuja el contorno de un rectángulo en el framebuffer.
 */
void Ssd1315_DrawRect(uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool on);

/**
 * @brief Rellena un rectángulo sólido en el framebuffer.
 */
void Ssd1315_FillRect(uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool on);

/**
 * @brief Dibuja un carácter ASCII (5x7 en celda 6x8) en (x, y).
 */
void Ssd1315_DrawChar(uint8_t x, uint8_t y, char c, bool inverted);

/**
 * @brief Dibuja una cadena ASCII en (x, y) con fuente 5x7 (celda 6x8).
 */
void Ssd1315_DrawText(uint8_t x, uint8_t y, const char *str, bool inverted);

/**
 * @brief Vuelca 1 página sucia por llamada sin bloquear el bucle principal.
 */
void Ssd1315_FlushStep(void);

#ifdef __cplusplus
}
#endif

#endif /* SSD1315_OLED_H */
