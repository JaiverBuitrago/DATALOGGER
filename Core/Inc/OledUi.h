#ifndef OLED_UI_H
#define OLED_UI_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Inicializa el estado de la interfaz OLED y realiza el primer render
 *        si la pantalla está presente.
 */
void OledUi_Init(void);

/**
 * @brief Procesa eventos de botones (vaciando la cola aunque la OLED no esté
 *        presente) y actualiza el framebuffer OLED solo cuando cambia el
 *        estado/texto o cada 500 ms para el reloj.
 */
void OledUi_Process(void);

#ifdef __cplusplus
}
#endif

#endif /* OLED_UI_H */
