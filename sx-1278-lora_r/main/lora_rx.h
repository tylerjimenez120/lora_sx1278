#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

void lora_rx_start(QueueHandle_t rx_queue);