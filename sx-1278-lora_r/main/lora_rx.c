#include "lora_rx.h"
#include "sx1278.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stdlib.h>

static const char *TAG = "LORA_RX";


//Variables privadas de estadísticas
static uint32_t s_pkt_ok   = 0; // paquetes recibidos correctamente
static uint32_t s_pkt_lost = 0; // paquetes perdidos detectados por SEQ
static int      s_last_seq = -1;// último SEQ recibido 
  // -1 indica que aún no llegó ninguno

//Se usan juntas para calcular la tasa de éxito cada 10 paquetes.

//Calcula y muestra las estadísticas
static void print_stats(void) {
    uint32_t total = s_pkt_ok + s_pkt_lost;
    float    rate  = total > 0 ? (s_pkt_ok * 100.0f / total) : 0;
    ESP_LOGI(TAG, "📊 OK=%lu | Perdidos=%lu | Éxito=%.1f%%",
             s_pkt_ok, s_pkt_lost, rate);
}


static void check_sequence(const char *data) {
    // busca "SEQ:" en el string "ID:01,T:25.3,SEQ:5"
    char *seq_ptr = strstr(data, "SEQ:");
    if (!seq_ptr) return; // no tiene SEQ → ignorar

    // extrae el número después de "SEQ:"
    // seq_ptr + 4 salta los 4 caracteres de "SEQ:"
    int seq = atoi(seq_ptr + 4);
    // s_last_seq >= 0 → ya llegó al menos un paquete antes
    // seq > s_last_seq + 1 → hubo un salto
    if (s_last_seq >= 0 && seq > s_last_seq + 1) {
        // ejemplo: s_last_seq=3, seq=6 → perdidos = 6-3-1 = 2
        int lost = seq - s_last_seq - 1;
        s_pkt_lost += lost;
        ESP_LOGW(TAG, "⚠️  %d perdido(s) | SEQ %d → %d",
                 lost, s_last_seq, seq);
    }
    // actualizar último SEQ recibido
    s_last_seq = seq;
}


static void rx_task(void *pvParameters) {
    // recibe la queue como parámetro desde lora_rx_start
    QueueHandle_t queue = (QueueHandle_t)pvParameters;
    lora_frame_t  frame;// aquí se copia el frame de la queue

    while (1) {
    // bloquea hasta que lora_rx_handler_task encole un frame
    // portMAX_DELAY → espera forever sin consumir CPU
        if (xQueueReceive(queue, &frame, portMAX_DELAY) != pdTRUE) continue;

        s_pkt_ok++; // contar paquete recibido

        // verificar si hubo paquetes perdidos por salto de SEQ
        check_sequence((char *)frame.data);

        // mostrar datos recibidos
        ESP_LOGI(TAG, "✅ '%s'", (char *)frame.data);
        ESP_LOGI(TAG, "   RSSI=%d dBm | SNR=%.1f dB | %d bytes",
                 frame.rssi, frame.snr, frame.len);

        // cada 10 paquetes mostrar estadísticas
        if (s_pkt_ok % 10 == 0) print_stats();
    }
}

void lora_rx_start(QueueHandle_t rx_queue) {
    xTaskCreate(rx_task, "rx_task", 4096, rx_queue, 5, NULL);
    // parámetro → rx_task lo recibe en pvParameters
    // prioridad — menor que lora_rx_handler_task (10)
               // handler procesa primero, rx_task consume después
    ESP_LOGI(TAG, "Tarea RX iniciada");
}