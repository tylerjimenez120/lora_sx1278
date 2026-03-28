#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "sx1278.h"
#include "lora_rx.h"

static const char *TAG = "MAIN";

void app_main(void) {
    ESP_LOGI(TAG, "=== ESP32 LoRa RX — Fase 1 ===");

// crea la queue — capacidad 5 frames
// compartida entre sx1278.c (produce) y lora_rx.c (consume)
    QueueHandle_t rx_queue = xQueueCreate(5, sizeof(lora_frame_t));
    if (!rx_queue) {
        ESP_LOGE(TAG, "Error creando queue");
        return; // sin queue no hay sistema
    }

    // inicializa hardware y crea lora_rx_handler_task
    if (!lora_init(rx_queue)) {
        ESP_LOGE(TAG, "Error inicializando SX1278");
        return;
    }

    // chip empieza a escuchar — MODE_RX_CONTINUOUS
    lora_receive();

    // crea rx_task que consume frames de la queue
    lora_rx_start(rx_queue);
}

/*
La queue se crea aquí y se pasa a dos lugares:
```
lora_init()     → sx1278.c la usa para producir frames
lora_rx_start() → lora_rx.c la usa para consumir frames
*/




