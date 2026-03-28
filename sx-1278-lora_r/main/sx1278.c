#include "sx1278.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "SX1278";

// ─────────────────────────────────────────────
//  Estado interno — solo RX
// ─────────────────────────────────────────────
static spi_device_handle_t s_spi      = NULL;
// igual que en TX — handle del dispositivo SPI
// todas las operaciones spi_read y spi_write lo usan
static QueueHandle_t       s_rx_queue = NULL;
// queue creada en main.c y pasada a lora_init
// lora_rx_handler_task encola frames aquí
// lora_rx.c los consume
static TaskHandle_t        s_rx_task  = NULL;
// handle de lora_rx_handler_task
// la ISR lo usa para notificar cuando llega un paquete

//A diferencia del TX que tenía s_tx_task, el RX tiene s_rx_queue y s_rx_task porque su trabajo es recibir y encolar paquetes.

// ─────────────────────────────────────────────
//  ISR — solo notifica RX done
// ─────────────────────────────────────────────
static void IRAM_ATTR dio0_isr_handler(void *arg) {
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_rx_task, &woken);
    portYIELD_FROM_ISR(woken);
    /*
    woken = pdFALSE → vuelve a la tarea anterior
woken = pdTRUE  → salta directo a s_rx_task porque tiene mayor prioridad
    */
}

// ─────────────────────────────────────────────
//  SPI
// ─────────────────────────────────────────────
static uint8_t spi_read(uint8_t reg) {
    spi_transaction_t t = {
        .length  = 16,
        .tx_data = { reg & 0x7F, 0x00 },
        .flags   = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA,
    };
    spi_device_transmit(s_spi, &t);
    return t.rx_data[1];
}

static void spi_write(uint8_t reg, uint8_t val) {
    spi_transaction_t t = {
        .length  = 16,
        .tx_data = { reg | 0x80, val },
        .flags   = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA,
    };
    spi_device_transmit(s_spi, &t);
}

// ─────────────────────────────────────────────
//  Reset físico
// ─────────────────────────────────────────────
static void lora_reset(void) {
    gpio_set_level(LORA_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(LORA_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
}

// ─────────────────────────────────────────────
//  Modo de operación
// ─────────────────────────────────────────────
static void set_mode(uint8_t mode) {
    spi_write(REG_OP_MODE, MODE_LONG_RANGE_MODE | mode);
}

// ─────────────────────────────────────────────
//  Tarea RX handler
//  Despertada por ISR → lee FIFO → encola frame
// ─────────────────────────────────────────────
static void lora_rx_handler_task(void *pvParameters) {
    while (1) {
        // tarea duerme aquí sin consumir CPU
        // ISR la despierta cuando DIO0 sube (paquete llegó)
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        // chip ya llenó el FIFO antes de avisar
        // leemos qué evento ocurrió        
        uint8_t irq = spi_read(REG_IRQ_FLAGS);
         // limpiamos flags — obligatorio para próxima interrupción
        spi_write(REG_IRQ_FLAGS, irq);

         // paquete llegó corrupto → descartar y volver a escuchar
        if (irq & IRQ_CRC_ERROR_MASK) {
            ESP_LOGW(TAG, "CRC error — descartado");
            lora_receive();// chip vuelve a MODE_RX_CONTINUOUS
            continue;//// vuelve a dormir en ulTaskNotifyTake
        }

        // frame vacío para rellenar con los datos del chip
        lora_frame_t frame = {0};

        // leer calidad de señal — el chip los calculó automáticamente
        frame.snr  = (int8_t)spi_read(REG_PKT_SNR_VALUE) / 4.0f;
        frame.rssi = -157 + spi_read(REG_PKT_RSSI_VALUE);

         // corrección cuando la señal es muy débil
        if (frame.snr < 0) frame.rssi += frame.snr;

         // cuántos bytes recibió el chip
        frame.len = spi_read(REG_RX_NB_BYTES);
        // protección para no pasarse del buffer
        if (frame.len > LORA_MAX_PAYLOAD) frame.len = LORA_MAX_PAYLOAD;

        // apuntar cursor FIFO al inicio del paquete recibido
        spi_write(REG_FIFO_ADDR_PTR, spi_read(REG_FIFO_RX_CURRENT_ADDR));

        // leer payload byte por byte del FIFO
        for (int i = 0; i < frame.len; i++) {
            frame.data[i] = spi_read(REG_FIFO);
        }
         // terminar string para poder usar con ESP_LOGI, strstr, etc
        frame.data[frame.len] = '\0';

        // entregar frame completo a lora_rx.c por la queue
        // timeout 10ms — si queue llena descarta el paquete
        if (xQueueSend(s_rx_queue, &frame, pdMS_TO_TICKS(10)) != pdTRUE) {
            ESP_LOGW(TAG, "Queue llena — descartado");
        }

        // chip vuelve a escuchar — listo para próximo paquete
        lora_receive();
    }
}
/*
xTaskCreate → lora_rx_handler_task arranca
    ↓
while(1)
    ↓
ulTaskNotifyTake → se duerme inmediatamente
    ↓
... espera ...
    ↓
chip recibe paquete → llena FIFO → DIO0 sube
    ↓
ISR notifica → tarea despierta
    ↓
lee IRQ → limpia → verifica CRC → lee FIFO → encola → lora_receive()
    ↓
while(1) → ulTaskNotifyTake → se duerme otra vez
*/



// ─────────────────────────────────────────────
//  Inicialización — recibe queue, crea tarea RX
// ─────────────────────────────────────────────
bool lora_init(QueueHandle_t rx_queue) {
    //main.c crea la queue y la pasa a lora_init
    //lora_rx_handler_task necesita acceder a la queue para encolar frames, pero es una función estática que no recibe parámetros útiles.
    //// lora_init la guarda en variable global del driver
    //Sin guardarla en s_rx_queue la tarea no tendría forma de acceder a ella.
    s_rx_queue = rx_queue;

    gpio_config_t rst_cfg = {
        .pin_bit_mask = (1ULL << LORA_RST),
        .mode         = GPIO_MODE_OUTPUT,
    };
    gpio_config(&rst_cfg);

    gpio_config_t dio_cfg = {
        .pin_bit_mask = (1ULL << LORA_DIO0),
        .mode         = GPIO_MODE_INPUT,
        .intr_type    = GPIO_INTR_POSEDGE,
    };
    gpio_config(&dio_cfg);

    spi_bus_config_t bus = {
        .miso_io_num   = LORA_MISO,
        .mosi_io_num   = LORA_MOSI,
        .sclk_io_num   = LORA_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
    };
    spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);

    spi_device_interface_config_t dev = {
        .clock_speed_hz = 1000000,
        .mode           = 0,
        .spics_io_num   = LORA_NSS,
        .queue_size     = 1,
    };
    spi_bus_add_device(SPI2_HOST, &dev, &s_spi);

    lora_reset();

    uint8_t version = spi_read(REG_VERSION);
    if (version != 0x12) {
        ESP_LOGE(TAG, "SX1278 no detectado | version=0x%02X", version);
        return false;
    }
    ESP_LOGI(TAG, "SX1278 detectado | version=0x%02X", version);

    set_mode(MODE_SLEEP);
    vTaskDelay(pdMS_TO_TICKS(10));

    lora_set_frequency(LORA_FREQUENCY);
    lora_set_spreading_factor(LORA_SF);
    lora_set_bandwidth(LORA_BW);
    lora_set_coding_rate(LORA_CR);
    lora_set_preamble_length(LORA_PREAMBLE_LEN);
    lora_set_sync_word(0x12);
    lora_enable_crc();

    spi_write(REG_FIFO_TX_BASE_ADDR, 0x00);
    spi_write(REG_FIFO_RX_BASE_ADDR, 0x00);
    spi_write(REG_LNA, spi_read(REG_LNA) | 0x03);
    spi_write(REG_MODEM_CONFIG3, 0x04);
    spi_write(REG_DIO_MAPPING1,  0x00);

    set_mode(MODE_STDBY);

    // Crear tarea RX antes de instalar ISR
    // lora_rx_handler_task la usa después cuando llega un paquete
    // PRIMERO crear la tarea → s_rx_task queda con valor válido
    xTaskCreate(lora_rx_handler_task, "lora_rx_handler",
                4096, NULL, 10, &s_rx_task);

//// DESPUÉS instalar ISR → ya tiene s_rx_task válido para notificar                
    gpio_install_isr_service(0);
    gpio_isr_handler_add(LORA_DIO0, dio0_isr_handler, NULL);
//La tarea se crea primero para garantizar que cuando llegue la primera interrupción s_rx_task ya apunta a algo válido.


    ESP_LOGI(TAG, "LoRa RX listo | %.0f MHz | SF%d | BW%.0f kHz | CR4/%d",
             LORA_FREQUENCY / 1E6, LORA_SF, LORA_BW / 1E3, LORA_CR);

    return true;
}

void lora_set_frequency(long frequency) {
    uint64_t frf = ((uint64_t)frequency << 19) / 32000000;
    spi_write(REG_FRF_MSB, (uint8_t)(frf >> 16));
    spi_write(REG_FRF_MID, (uint8_t)(frf >> 8));
    spi_write(REG_FRF_LSB, (uint8_t)(frf >> 0));
}

void lora_set_spreading_factor(int sf) {
    if (sf < 6)  sf = 6;
    if (sf > 12) sf = 12;
    if (sf == 6) {
        spi_write(REG_DETECTION_OPTIMIZE,  0xC5);
        spi_write(REG_DETECTION_THRESHOLD, 0x0C);
    } else {
        spi_write(REG_DETECTION_OPTIMIZE,  0xC3);
        spi_write(REG_DETECTION_THRESHOLD, 0x0A);
    }
    spi_write(REG_MODEM_CONFIG2,
              (spi_read(REG_MODEM_CONFIG2) & 0x0F) | ((sf << 4) & 0xF0));
}

void lora_set_bandwidth(long sbw) {
    int bw;
    if      (sbw <= 7800)   bw = 0;
    else if (sbw <= 10400)  bw = 1;
    else if (sbw <= 15600)  bw = 2;
    else if (sbw <= 20800)  bw = 3;
    else if (sbw <= 31250)  bw = 4;
    else if (sbw <= 41700)  bw = 5;
    else if (sbw <= 62500)  bw = 6;
    else if (sbw <= 125000) bw = 7;
    else if (sbw <= 250000) bw = 8;
    else                    bw = 9;
    spi_write(REG_MODEM_CONFIG1,
              (spi_read(REG_MODEM_CONFIG1) & 0x0F) | (bw << 4));
}

void lora_set_coding_rate(int denominator) {
    if (denominator < 5) denominator = 5;
    if (denominator > 8) denominator = 8;
    int cr = denominator - 4;
    spi_write(REG_MODEM_CONFIG1,
              (spi_read(REG_MODEM_CONFIG1) & 0xF1) | (cr << 1));
}

void lora_set_preamble_length(long length) {
    spi_write(REG_PREAMBLE_MSB, (uint8_t)(length >> 8));
    spi_write(REG_PREAMBLE_LSB, (uint8_t)(length >> 0));
}

void lora_set_sync_word(int sw) {
    spi_write(REG_SYNC_WORD, sw);
}

void lora_enable_crc(void) {
    spi_write(REG_MODEM_CONFIG2,
              spi_read(REG_MODEM_CONFIG2) | 0x04);
}

// ─────────────────────────────────────────────
//  RX — poner chip en escucha continua
// ─────────────────────────────────────────────
void lora_receive(void) {
    spi_write(REG_DIO_MAPPING1, 0x00);
    set_mode(MODE_RX_CONTINUOUS);
}