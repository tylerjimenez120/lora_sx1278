#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

// ─────────────────────────────────────────────
//  Pines SPI
// ─────────────────────────────────────────────
#define LORA_SCK    18
#define LORA_MISO   19
#define LORA_MOSI   23
#define LORA_NSS    5
#define LORA_RST    14
#define LORA_DIO0   26

// ─────────────────────────────────────────────
//  Parámetros LoRa
// ─────────────────────────────────────────────
#define LORA_FREQUENCY      433E6
#define LORA_SF             9
#define LORA_BW             125E3
#define LORA_CR             5
#define LORA_TX_POWER       17
#define LORA_PREAMBLE_LEN   8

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

// ─────────────────────────────────────────────
//  Registros SX1278
// ─────────────────────────────────────────────
#define REG_FIFO                 0x00
#define REG_OP_MODE              0x01
#define REG_FRF_MSB              0x06
#define REG_FRF_MID              0x07
#define REG_FRF_LSB              0x08
#define REG_PA_CONFIG            0x09
#define REG_LNA                  0x0C
#define REG_FIFO_ADDR_PTR        0x0D
#define REG_FIFO_TX_BASE_ADDR    0x0E
#define REG_FIFO_RX_BASE_ADDR    0x0F
#define REG_FIFO_RX_CURRENT_ADDR 0x10
#define REG_IRQ_FLAGS            0x12
#define REG_RX_NB_BYTES          0x13
#define REG_PKT_SNR_VALUE        0x19
#define REG_PKT_RSSI_VALUE       0x1A
#define REG_MODEM_CONFIG1        0x1D
#define REG_MODEM_CONFIG2        0x1E
#define REG_PREAMBLE_MSB         0x20
#define REG_PREAMBLE_LSB         0x21
#define REG_PAYLOAD_LENGTH       0x22
#define REG_MODEM_CONFIG3        0x26
#define REG_DETECTION_OPTIMIZE   0x31
#define REG_DETECTION_THRESHOLD  0x37
#define REG_SYNC_WORD            0x39
#define REG_DIO_MAPPING1         0x40
#define REG_VERSION              0x42
#define REG_PA_DAC               0x4D

// ─────────────────────────────────────────────
//  Modos de operación
// ─────────────────────────────────────────────
#define MODE_LONG_RANGE_MODE     0x80
#define MODE_SLEEP               0x00
#define MODE_STDBY               0x01
#define MODE_TX                  0x03
#define MODE_RX_CONTINUOUS       0x05

// ─────────────────────────────────────────────
//  IRQ flags
// ─────────────────────────────────────────────
#define IRQ_TX_DONE_MASK         0x08
#define IRQ_RX_DONE_MASK         0x40
#define IRQ_CRC_ERROR_MASK       0x20

// ─────────────────────────────────────────────
//  API pública
//  rx_queue → NULL en TX, válida en RX
// ─────────────────────────────────────────────
bool  lora_init(QueueHandle_t rx_queue);

void  lora_set_frequency(long frequency);
void  lora_set_spreading_factor(int sf);
void  lora_set_bandwidth(long sbw);
void  lora_set_coding_rate(int denominator);
void  lora_set_tx_power(int level);
void  lora_set_preamble_length(long length);
void  lora_set_sync_word(int sw);
void  lora_enable_crc(void);

// TX
void  lora_begin_packet(void);
void  lora_write(const uint8_t *buffer, size_t size);
bool  lora_end_packet(void);

// RX
void  lora_receive(void);