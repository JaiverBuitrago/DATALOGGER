#ifndef CONFIG_NVM_H
#define CONFIG_NVM_H

#include "AppConfig.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Carga la configuración desde Flash interna (slots A/B en Bank 2).
 * @param outCfg Destino donde se copia la configuración válida más reciente.
 * @return true si se encontró al menos un slot válido (magic, version y CRC-32),
 *         false si ambos slots están vacíos o corruptos.
 */
bool ConfigNvm_Load(AppConfig_t *outCfg);

/**
 * @brief Guarda la configuración en el slot alterno de Flash interna Bank 2.
 * @param cfg Configuración a persistir.
 * @return true si borrado, programación quadword y verificación readback tuvieron éxito.
 */
bool ConfigNvm_Save(const AppConfig_t *cfg);

/**
 * @brief Borra ambos sectores NVM (Bank 2 sectores 126 y 127) para reset de fábrica.
 * @return true si el borrado tuvo éxito.
 */
bool ConfigNvm_EraseAll(void);

#ifdef __cplusplus
}
#endif

#endif /* CONFIG_NVM_H */
