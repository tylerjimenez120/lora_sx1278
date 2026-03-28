#include "sx1278.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"

static const char *TAG = "SX1278";

// ─────────────────────────────────────────────
//  Estado interno — solo TX
// ─────────────────────────────────────────────
static spi_device_handle_t s_spi     = NULL;
/*
// handle del dispositivo SPI
// se llena en lora_init cuando se registra el SX1278 en el bus
// todas las operaciones spi_read y spi_write lo usan
*/
static TaskHandle_t        s_tx_task = NULL;
/*
// handle de la tarea que llamó lora_end_packet
// la ISR lo usa para saber a quién notificar cuando TX termina
// se llena justo antes de transmitir y se limpia al terminar
*/


// ─────────────────────────────────────────────
//  ISR — solo notifica TX done
//DIO0 sube → ISR despierta s_tx_task → sale de ISR → corre s_tx_task inmediatamente
// ─────────────────────────────────────────────
static void IRAM_ATTR dio0_isr_handler(void *arg) {
    BaseType_t woken = pdFALSE;
    // asume que no hay cambio de contexto necesario
    vTaskNotifyGiveFromISR(s_tx_task, &woken);
    // notifica a s_tx_task que estaba dormida en ulTaskNotifyTake
// FreeRTOS evalúa prioridades y actualiza woken:
// → woken = pdTRUE porque s_tx_task (prioridad 5)
//   tiene mayor prioridad que cualquier tarea que esté corriendo ahora
    portYIELD_FROM_ISR(woken);
    // woken = pdTRUE → al salir de la ISR no vuelve a la tarea anterior
//                  salta directamente a s_tx_task
//                  lora_end_packet continúa sin demora
}

// ─────────────────────────────────────────────
//  SPI -leer el estado actual del chip
// ─────────────────────────────────────────────
static uint8_t spi_read(uint8_t reg) {
    spi_transaction_t t = {
        .length  = 16,
        // 16 bits = 2 bytes en total
        .tx_data = { reg & 0x7F, 0x00 },
        // byte 1: reg & 0x7F → dirección con bit7=0 = "quiero leer"
// byte 2: 0x00       → relleno obligatorio, SPI siempre envía al
        .flags   = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA,
    };
    spi_device_transmit(s_spi, &t);
    return t.rx_data[1];
}
/*
 arma la petición: "dame el contenido del registro X"
 bit7=0 en el primer byte significa lectura
 envía 2 bytes por MOSI, recibe 2 bytes por MISO simultáneamente
 retorna rx_data[1] porque rx_data[0] siempre es basura
*/

//para configurar y controlar el chip
static void spi_write(uint8_t reg, uint8_t val) {
    spi_transaction_t t = {
        .length  = 16,// 16 bits = 2 bytes en total
        .tx_data = { reg | 0x80, val },
        .flags   = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA,
    };
    spi_device_transmit(s_spi, &t);
}
/*
 igual que spi_read pero:
 bit7=1 en el primer byte significa escritura  (reg | 0x80)
 segundo byte es el valor a escribir (val)
 no retorna nada — no nos importa lo que el chip responde
*/

// ─────────────────────────────────────────────
//  Reset físico
// ─────────────────────────────────────────────
static void lora_reset(void) {
    gpio_set_level(LORA_RST, 0);// RST bajo → chip se apaga
    vTaskDelay(pdMS_TO_TICKS(10));// espera que el chip se apague completamente
    gpio_set_level(LORA_RST, 1);// RST alto → chip enciende
    vTaskDelay(pdMS_TO_TICKS(10));// espera que el chip arranque internamente
}

// ─────────────────────────────────────────────
//  Modo de operación
// ─────────────────────────────────────────────
static void set_mode(uint8_t mode) {
    spi_write(REG_OP_MODE, MODE_LONG_RANGE_MODE | mode);
}
// siempre combina con 0x80 para mantener LoRa activo
// sin esto el chip entraría en FSK


// ─────────────────────────────────────────────
//  Inicialización — sin queue, sin tarea RX
// ─────────────────────────────────────────────
bool lora_init(void) {
    gpio_config_t rst_cfg = {
        .pin_bit_mask = (1ULL << LORA_RST),
        .mode         = GPIO_MODE_OUTPUT,
    };
    gpio_config(&rst_cfg);
    // RST como salida → para hacer reset físico

    gpio_config_t dio_cfg = {
        .pin_bit_mask = (1ULL << LORA_DIO0),
        .mode         = GPIO_MODE_INPUT,
        .intr_type    = GPIO_INTR_POSEDGE,
    };
    gpio_config(&dio_cfg);
    // DIO0 como entrada con interrupción en flanco de subida
// flanco de subida = cuando DIO0 pasa de 0 a 1


// registra los pines físicos del bus
//configura el bus físico (los cables)
    spi_bus_config_t bus = {
        .miso_io_num   = LORA_MISO,//GPIO19
        .mosi_io_num   = LORA_MOSI,//GPIO23
        .sclk_io_num   = LORA_SCK,//GPIO18
        .quadwp_io_num = -1,//no usamos spi quad
        .quadhd_io_num = -1,
    };
    spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);//Inicializa el bus SPI físico:
     // cuál de los buses SPI del ESP32 usar
                // el ESP32 tiene SPI1, SPI2 y SPI3
                // SPI2 es el más común para periféricos


// registra el SX1278 como dispositivo en el bus
// registra quién está conectado a ese bus
    spi_device_interface_config_t dev = {
        .clock_speed_hz = 1000000,//1MHz
        .mode           = 0,// SPI modo 0 — requerido por SX1278
        .spics_io_num   = LORA_NSS,// chip select GPIO5 , útil cuando hay varios dispositivos en el mismo bus SPI
        .queue_size     = 1, // una transacción a la vez
    };
    spi_bus_add_device(SPI2_HOST, &dev, &s_spi); // guarda handle en s_spi
     // en qué bus está el dispositivo
     // configuración del dispositivo
            // velocidad, modo SPI, pin NSS



    //Reset y verificación
    lora_reset();

    uint8_t version = spi_read(REG_VERSION);
    if (version != 0x12) {
        ESP_LOGE(TAG, "SX1278 no detectado | version=0x%02X", version);
        // chip no responde → error
        return false;
    }
    ESP_LOGI(TAG, "SX1278 detectado | version=0x%02X", version);


    // algunos registros solo se pueden escribir en sleep
// SF, frecuencia, BW deben configurarse aquí
    set_mode(MODE_SLEEP);
    vTaskDelay(pdMS_TO_TICKS(10));

    lora_set_frequency(LORA_FREQUENCY);//433
    lora_set_spreading_factor(LORA_SF);//sf9
    lora_set_bandwidth(LORA_BW);//125
    lora_set_coding_rate(LORA_CR);//4/5
    lora_set_tx_power(LORA_TX_POWER);//17dbm
    lora_set_preamble_length(LORA_PREAMBLE_LEN);//8 simbolos
    lora_set_sync_word(0x12);//red privada
    lora_enable_crc();//crc en hardware

    spi_write(REG_FIFO_TX_BASE_ADDR, 0x00);// buffer TX empieza en posición 0
    spi_write(REG_FIFO_RX_BASE_ADDR, 0x00);// buffer RX empieza en posición 0
    spi_write(REG_LNA, spi_read(REG_LNA) | 0x03);// LNA boost → mejor sensibilidad RX
    spi_write(REG_MODEM_CONFIG3, 0x04);  // AGC automático
    spi_write(REG_DIO_MAPPING1,  0x00); // DIO0 → RX done por defecto

    set_mode(MODE_STDBY);  // chip listo

    // ISR — sin tarea RX, solo notificará s_tx_task
    gpio_install_isr_service(0);// habilita interrupciones GPIO
    gpio_isr_handler_add(LORA_DIO0, dio0_isr_handler, NULL);// asocia ISR a DIO0

    ESP_LOGI(TAG, "LoRa TX listo | %.0f MHz | SF%d | BW%.0f kHz | CR4/%d",
             LORA_FREQUENCY / 1E6, LORA_SF, LORA_BW / 1E3, LORA_CR);

    return true;
}

//Convierte 433MHz a un número que el SX1278 entiende y lo escribe en 3 registros
void lora_set_frequency(long frequency) {
    uint64_t frf = ((uint64_t)frequency << 19) / 32000000;
    spi_write(REG_FRF_MSB, (uint8_t)(frf >> 16));
    spi_write(REG_FRF_MID, (uint8_t)(frf >> 8));
    spi_write(REG_FRF_LSB, (uint8_t)(frf >> 0));
}

//// limita el rango válido del Ra-01
void lora_set_tx_power(int level) {
    if (level > 17) level = 17;//maximo 17 dBm
    if (level < 2)  level = 2;//minimo 2dBm
    // 0x80 activa el pin PA_BOOST del Ra-01
// level - 2 convierte a escala interna del chip
    spi_write(REG_PA_CONFIG, 0x80 | (level - 2));
    // configuración estándar del amplificador — siempre 0x84
    spi_write(REG_PA_DAC, 0x84);
}

void lora_set_spreading_factor(int sf) {
    if (sf < 6)  sf = 6;//sf minimo de sx1278
    if (sf > 12) sf = 12;//sf maximo de sx1278
    if (sf == 6) {
        spi_write(REG_DETECTION_OPTIMIZE,  0xC5);//valores especiales requeridos por el datasheet
        spi_write(REG_DETECTION_THRESHOLD, 0x0C);
        // SF6 necesita configuración diferente para detectar símbolos correctamente
    } else {
        spi_write(REG_DETECTION_OPTIMIZE,  0xC3);//valores normales
        spi_write(REG_DETECTION_THRESHOLD, 0x0A);//sf7 a sf12
    }
    //Escribir SF en REG_MODEM_CONFIG2
    spi_write(REG_MODEM_CONFIG2,
              (spi_read(REG_MODEM_CONFIG2) & 0x0F) | ((sf << 4) & 0xF0));
              /*
              paso 1 → [00][otras cosas]  ← aquí están guardadas temporalmente
              paso 2 → [SF9][00000000]    ← SF nuevo preparado aparte
              paso 3 → OR de los dos:
                   [00][otras cosas]
                   [SF9][00000000]
          ───────────────
                   [SF9][otras cosas] ← se combinan

                   Las otras cosas nunca salen del registro, solo se leen, se preservan en la variable y se devuelven al final.
              */
}

//El SX1278 no acepta Hz directamente, solo códigos del 0 al 9:
// convierte Hz al código interno del chip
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
              /*// REG_MODEM_CONFIG1 también tiene dos partes:
// bits 7-4 → BW   ← queremos cambiar esto
// bits 3-0 → CR   ← queremos preservar esto

// mismo patrón que SF:
// lee → borra BW → mete código nuevo → preserva CR
              */
}

void lora_set_coding_rate(int denominator) {
    if (denominator < 5) denominator = 5;
    if (denominator > 8) denominator = 8;
    int cr = denominator - 4;
    spi_write(REG_MODEM_CONFIG1,
              (spi_read(REG_MODEM_CONFIG1) & 0xF1) | (cr << 1));
}
/*
1. leer registro actual
2. borrar solo los bits que queremos cambiar
3. meter el valor nuevo en esos bits
4. escribir resultado preservando los demás bits
*/

//El valor del preámbulo no cabe en 1 byte — se divide en 2 registros
void lora_set_preamble_length(long length) {
    spi_write(REG_PREAMBLE_MSB, (uint8_t)(length >> 8));
    spi_write(REG_PREAMBLE_LSB, (uint8_t)(length >> 0));
}
/*
El SX1278 reserva 2 bytes (16 bits) para la longitud del preámbulo en sus registros. Por eso necesita MSB y LSB.
*/

void lora_set_sync_word(int sw) {
    spi_write(REG_SYNC_WORD, sw);
}
// 0x12 → red privada, solo dispositivos con el mismo valor se escuchan
// 0x34 → LoRaWAN público
// cabe en 1 byte → un solo registro

void lora_enable_crc(void) {
    spi_write(REG_MODEM_CONFIG2,
              spi_read(REG_MODEM_CONFIG2) | 0x04);
}
/*
// REG_MODEM_CONFIG2:
// bits 7-4 → SF      ← preservar
// bit  2   → CRC     ← activar
// bits 1-0 → otros   ← preservar

// 0x04 = 00000100 → solo activa el bit2
// OR preserva todos los demás bits
*/



// ─────────────────────────────────────────────
//  TX
// ─────────────────────────────────────────────
//Prepara el chip para recibir el payload antes de transmitir
void lora_begin_packet(void) {
    //El chip debe estar en standby para poder escribir en el FIFO. No puedes escribir mientras está transmitiendo o recibiendo.
    set_mode(MODE_STDBY);
    //El FIFO tiene un cursor interno que indica dónde escribir el próximo byte. Lo resetea a la posición 0
    //Sin esto el cursor podría estar en cualquier posición del paquete anterior y escribirías encima de datos viejos
    spi_write(REG_FIFO_ADDR_PTR,  0x00);
    //Resetea el contador de longitud a cero. lora_write irá sumando bytes aquí. Al final el chip sabe exactamente cuántos bytes transmitir
    spi_write(REG_PAYLOAD_LENGTH, 0x00);
}
/*
chip en standby       → listo para escribir
cursor FIFO en 0      → empieza desde el principio
longitud en 0         → cuenta desde cero
Es como preparar una hoja en blanco antes de escribir.
*/

//Mete el payload en el FIFO del chip
void lora_write(const uint8_t *buffer, size_t size) {
    // escribe cada byte del payload en el FIFO
    // cada escritura avanza el cursor automáticamente
    for (size_t i = 0; i < size; i++) {
        spi_write(REG_FIFO, buffer[i]);
    }
    // lee longitud actual + suma los bytes escritos
    // el chip necesita saber cuántos bytes transmitir
    spi_write(REG_PAYLOAD_LENGTH,
              spi_read(REG_PAYLOAD_LENGTH) + size);
}
/*
Se suma y no se sobreescribe directamente porque puedes llamar lora_write varias veces antes de lora_end_packet
*/

bool lora_end_packet(void) {
    //Guarda el handle de la tarea actual para que la ISR sepa a quién notificar cuando TX termine.
    s_tx_task = xTaskGetCurrentTaskHandle();
    //Limpia notificaciones pendientes antes de transmitir. Timeout=0 significa no espera, solo limpia y continúa.
    ulTaskNotifyTake(pdTRUE, 0);

    // DIO0 → TX done (bits 7-6 = 01)
    //Mapea DIO0 a TX done. Sin esto DIO0 nunca sube cuando termina la transmisión porque por defecto está mapeado a RX done.
    spi_write(REG_DIO_MAPPING1, 0x40);

    //Le dice al chip "transmite ahora". El chip toma el FIFO y emite todo por la antena: preámbulo + sync + header + payload + CRC.
    set_mode(MODE_TX);

    // Diagnóstico
    uint8_t mode = spi_read(REG_OP_MODE);
    ESP_LOGI(TAG, "REG_OP_MODE = 0x%02X (esperado 0x83)", mode);
    ESP_LOGI(TAG, "DIO0 = %d (esperado 0)", gpio_get_level(LORA_DIO0));

    /*
        //Tarea se duerme esperando que ISR notifique TX done
    retorna 0 → timeout 5s → chip no respondió → return false
retorna 1 → ISR notificó → TX completado → continúa
“No hagas nada (bloquéate) hasta que:
  1) llegue una notificación → despierta inmediatamente
  2) pasen 5 segundos → timeout”
    */
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000)) == 0) {
        uint8_t irq = spi_read(REG_IRQ_FLAGS);
        uint8_t mod = spi_read(REG_OP_MODE);
        ESP_LOGE(TAG, "TX timeout | IRQ=0x%02X | MODE=0x%02X | DIO0=%d",
                 irq, mod, gpio_get_level(LORA_DIO0));
        s_tx_task = NULL;
        set_mode(MODE_STDBY);
        return false;
    }

    // Limpiar flag TX done
    //Limpia el flag TX done del chip. Si no se limpia el chip no genera nuevas interrupciones.
    spi_write(REG_IRQ_FLAGS, IRQ_TX_DONE_MASK);

    //Limpia el handle y avisa que la transmisión fue exitosa.
    s_tx_task = NULL;
    set_mode(MODE_STDBY);
    return true;
}