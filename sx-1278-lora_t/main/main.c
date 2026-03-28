#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "sx1278.h"
#include "lora_tx.h"

static const char *TAG = "MAIN";

//Simple y limpio. Solo inicializa y arranca:
void app_main(void) {
    ESP_LOGI(TAG, "=== ESP32 LoRa TX — Fase 1 ===");

    // inicializa hardware SX1278
                 // si falla → return, no arranca nada
    if (!lora_init()) {
        ESP_LOGE(TAG, "Error inicializando SX1278");
        return;
    }
// crea tarea TX y la deja corriendo
                 // desde aquí main.c no hace nada más
                 // la tarea TX corre sola indefinidamente
    lora_tx_start();
}