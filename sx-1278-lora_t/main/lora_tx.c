#include "lora_tx.h"
#include "sx1278.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>

static const char *TAG = "LORA_TX";

static float s_temp      = 25.0f;  // temperatura actual, empieza en 25°C
static float s_direction = 0.3f;  //  cuánto sube/baja por lectura

//Oscila indefinidamente entre 18°C y 35°C.
static float sensor_read_temperature(void) {
    s_temp += s_direction;
    if (s_temp >= 35.0f) { s_temp = 35.0f; s_direction = -0.3f; }
    if (s_temp <= 18.0f) { s_temp = 18.0f; s_direction =  0.3f; }
    return s_temp;
}
// cada llamada sube o baja 0.3°C
// cuando llega a 35°C invierte dirección → empieza a bajar
// cuando llega a 18°C invierte dirección → empieza a subir
// resultado: 25 → 25.3 → 25.6 → ... → 35 → 34.7 → ... → 18 → 18.3 → ...


static int build_payload(char *buf, size_t buf_size, uint8_t seq, float temp) 
{
    // retorna la longitud real del string
    // lora_write la usa para saber cuántos bytes transmitir
    return snprintf(buf, buf_size, "ID:%02X,T:%.1f,SEQ:%d",
                    SENSOR_ID, temp, seq);
}
// resultado: "ID:01,T:25.3,SEQ:1"
// %02X  → SENSOR_ID en hexadecimal con 2 dígitos  → 01
// %.1f  → temperatura con 1 decimal               → 25.3
// %d    → SEQ en decimal                          → 1



static void tx_task(void *pvParameters) {
    char    payload[64];// buffer donde se construye el string
    uint8_t seq = 0;//contador de secuencia

    while (1) {
        // 1. leer temperatura simulada
        float temp = sensor_read_temperature();
        seq++;//incrementar la secuencia

        // 2. construir string "ID:01,T:25.3,SEQ:1"
        int len = build_payload(payload, sizeof(payload), seq, temp);

        ESP_LOGI(TAG, "Enviando → '%s'", payload);

        //3. transmitir por LoRa
        lora_begin_packet(); //limpia FIFO
        lora_write((uint8_t *)payload, len); //mete payload en FIFO

        if (lora_end_packet()) { //disparamos la transmision
            ESP_LOGI(TAG, "✅ ok | SEQ=%d | T=%.1f°C", seq, temp);//✅ chip confirmó TX done
        } else {
            ESP_LOGE(TAG, "❌ error | SEQ=%d", seq);//timeout error
        }

        //4. esperar 5 segundos para proxima transmision
        vTaskDelay(pdMS_TO_TICKS(TX_INTERVAL_MS));
    }
}


void lora_tx_start(void) {
    xTaskCreate(tx_task, "tx_task", 4096, NULL, 5, NULL);
    ESP_LOGI(TAG, "Tarea TX iniciada | intervalo=%dms", TX_INTERVAL_MS);
}// funcion, nombre, stack, sin parametros, prioridad, no hay handler
