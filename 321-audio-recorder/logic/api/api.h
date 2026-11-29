#pragma once

#include "logic/stream-task/stream-task.h"
#include "logic/telemetry-task/telemetry-task.h"
#include "stdio-text-protocol/stdio-text-protocol.h"

void api_handle(const command_t *command);

// печатает запись телеметрии строкой tm: <время, мкс> <напряжение, В>
// <температура, °C>
void api_print_telemetry(const telemetry_record_t *record);

void print_dma_cap(const uint16_t *samples, uint32_t count, uint32_t time_us);

void api_send_frame(const stream_header_t *header, const uint8_t *data,
                    uint32_t bytes);
