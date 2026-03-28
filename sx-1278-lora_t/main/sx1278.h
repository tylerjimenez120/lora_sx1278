#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// ─────────────────────────────────────────────
//  Pines SPI - pines GPIO del ESP32 conectados al Ra-01.
// ─────────────────────────────────────────────
#define LORA_SCK    18
#define LORA_MISO   19
#define LORA_MOSI   23
#define LORA_NSS    5
#define LORA_RST    14
#define LORA_DIO0   26
/*
SCK, MISO, MOSI → pines SPI por defecto del ESP32
                   el hardware SPI interno los usa automáticamente
                   podrías usar otros pero necesitarías configuración extra

NSS  → chip select, cualquier GPIO sirve
RST  → reset físico, cualquier GPIO sirve
DIO0 → interrupción, cualquier GPIO sirve
*/


// ─────────────────────────────────────────────
//  Parámetros LoRa
// ─────────────────────────────────────────────
#define LORA_FREQUENCY      433E6 //frecuencia de operacion --> 433Mhz
#define LORA_SF             9 //Spreading Factor --> cuando divisiones tiene el rango de frencuencia
#define LORA_BW             125E3 //ancho de banda
#define LORA_CR             5 //bit de correccion de errores
#define LORA_TX_POWER       17 //potencia de transmision
#define LORA_PREAMBLE_LEN   8 // preambulo --> cantidad d chirps identicos antes del payload
                            //8 chirps → receptor los usa para sincronizarse


// ─────────────────────────────────────────────
//  Trama LoRa
// ─────────────────────────────────────────────
#define LORA_MAX_PAYLOAD    64

typedef struct {
    uint8_t data[LORA_MAX_PAYLOAD];
    uint8_t len;
    int     rssi;
    float   snr;
} lora_frame_t;
/*
uint8_t data[LORA_MAX_PAYLOAD]  → los bytes del payload a transmitir
                                   "ID:01,T:25.3,SEQ:1"

uint8_t len                     → cuántos bytes vamos a transmitir
                                   20 bytes en este caso

int     rssi                    → no se usa en TX
float   snr                     → no se usa en TX
//Porque rssi y snr son datos que solo existen cuando recibes un paquete.

TX → solo envía datos
     no sabe qué tan fuerte llegó su señal al otro lado
     no sabe la calidad de señal en el receptor

RX → recibe datos + mide RSSI y SNR
     el chip los calcula automáticamente al recibir
     los guarda en REG_PKT_RSSI_VALUE y REG_PKT_SNR_VALUE
*/


// ─────────────────────────────────────────────
//  Registros SX1278
// ─────────────────────────────────────────────
// FIFO — buffer de datos
#define REG_FIFO                 0x00   // leer/escribir datos
#define REG_FIFO_ADDR_PTR        0x0D   // cursor actual del FIFO
#define REG_FIFO_TX_BASE_ADDR    0x0E   // inicio buffer TX
#define REG_FIFO_RX_BASE_ADDR    0x0F   // inicio buffer RX
#define REG_FIFO_RX_CURRENT_ADDR 0x10   // donde empezó el último paquete RX

// Control del chip
#define REG_OP_MODE              0x01   // modo actual (sleep, stdby, TX, RX)
#define REG_IRQ_FLAGS            0x12   // eventos pendientes (TX done, RX done, CRC error)
#define REG_VERSION              0x42   // versión del chip (siempre 0x12 en SX1278)

// Frecuencia — 433MHz dividido en 3 bytes
#define REG_FRF_MSB              0x06   // byte alto
#define REG_FRF_MID              0x07   // byte medio
#define REG_FRF_LSB              0x08   // byte bajo

// Potencia y sensibilidad
#define REG_PA_CONFIG            0x09   // potencia TX
#define REG_PA_DAC               0x4D   // amplificador TX
#define REG_LNA                  0x0C   // amplificador de bajo ruido RX

// Configuración LoRa
#define REG_MODEM_CONFIG1        0x1D   // BW + CR
#define REG_MODEM_CONFIG2        0x1E   // SF + CRC
#define REG_MODEM_CONFIG3        0x26   // AGC
#define REG_PREAMBLE_MSB         0x20   // longitud preámbulo byte alto
#define REG_PREAMBLE_LSB         0x21   // longitud preámbulo byte bajo
#define REG_PAYLOAD_LENGTH       0x22   // longitud payload
#define REG_SYNC_WORD            0x39   // identificador de red
#define REG_DIO_MAPPING1         0x40   // qué evento activa DIO0
#define REG_DETECTION_OPTIMIZE   0x31   // ajuste fino SF6
#define REG_DETECTION_THRESHOLD  0x37   // ajuste fino SF6

// Info del paquete recibido
#define REG_RX_NB_BYTES          0x13   // cuántos bytes llegaron
#define REG_PKT_SNR_VALUE        0x19   // calidad de señal
#define REG_PKT_RSSI_VALUE       0x1A   // potencia de señal



// ─────────────────────────────────────────────
//  Modos de operación
//Siempre se combinan con OR
//set_mode(MODE_TX) → spi_write(REG_OP_MODE, 0x80 | 0x03 = 0x83)
// ─────────────────────────────────────────────
#define MODE_LONG_RANGE_MODE     0x80
/*
// bit7=1 → activa modo LoRa
                             // siempre se combina con los demás con OR
                             // sin esto el chip entraría en FSK
*/
#define MODE_SLEEP               0x00
/*
// consumo mínimo
                             // se usa para configurar registros importantes
*/
#define MODE_STDBY               0x01
/*
// despierto pero sin TX ni RX
                             // estado de espera entre operaciones
*/
#define MODE_TX                  0x03
/*
// transmitiendo
                             // chip toma FIFO y emite chirps por antena
*/
#define MODE_RX_CONTINUOUS       0x05
/*
// escuchando indefinidamente
                             // solo en el ESP32 RX
*/

// ─────────────────────────────────────────────
//  IRQ flags
// ─────────────────────────────────────────────
#define IRQ_TX_DONE_MASK         0x08
/*
IRQ_TX_DONE_MASK    0x08  // bit3 → chip terminó de transmitir
                           // DIO0 sube → ISR notifica → lora_end_packet continúa
*/
#define IRQ_RX_DONE_MASK         0x40
/*
IRQ_RX_DONE_MASK    0x40  // bit6 → llegó un paquete completo
                           // DIO0 sube → ISR notifica → lora_rx_handler_task lee FIFO
*/
#define IRQ_CRC_ERROR_MASK       0x20
/*
// bit5 → paquete llegó pero está corrupto
                           // se verifica junto con RX_DONE
                           // si está activo → descartar paquete
*/


// ─────────────────────────────────────────────
//  API pública
//  rx_queue → NULL en TX, válida en RX
// ─────────────────────────────────────────────
bool  lora_init(void); //inicializa todo el hardware

void  lora_set_frequency(long frequency); //433MHz
void  lora_set_spreading_factor(int sf); // SF9
void  lora_set_bandwidth(long sbw); // 125kHz
void  lora_set_coding_rate(int denominator); //CR 4/5
void  lora_set_tx_power(int level); //17dBm
void  lora_set_preamble_length(long length); //8 símbolos
void  lora_set_sync_word(int sw); //red privada 0x12
void  lora_enable_crc(void); //CRC en hardware

// TX // TX — se llaman cada vez que transmites
void  lora_begin_packet(void); //limpia FIFO
void  lora_write(const uint8_t *buffer, size_t size); //mete datos en FIFO
bool  lora_end_packet(void); //dispara transmisión y espera

// RX // RX — solo en el ESP32 receptor
void  lora_receive(void); //pone chip en escucha continua