#include "logic/stream-task/stream-task.h"
#include "platform/platform.h"
#include <stddef.h>
#include <stdint.h>

static stream_task_callback_t send_frame = NULL;
static stream_state_t state;
static uint8_t bit_depth;
static uint16_t frame_number;
static uint32_t frames_sent;
static uint32_t samples_sent;

void stream_task_init(stream_task_callback_t on_frame) {
  if (on_frame != NULL) {
    send_frame = on_frame;
  }
  state = STREAM_STATE_IDLE;
}

// bits — 16 или 8; false — АЦП занят или разрядность не та
bool stream_task_start(uint8_t bits) {
  if (state == STREAM_STATE_RUN) {
    return false;
  }
  if (!platform_stream_start(bits)) {
    // platform отказал: АЦП занят или неподходящая разрядность
    return false;
  }
  bit_depth = bits;
  frame_number = 0;
  frames_sent = 0;
  samples_sent = 0;
  state = STREAM_STATE_RUN;
  return true;
}

void stream_task_stop(void) {
  platform_stream_stop();
  state = STREAM_STATE_IDLE;
}

stream_state_t stream_task_get_state(void) { return state; }

uint8_t stream_task_get_bits(void) { return bit_depth; }

// вызывается на каждой итерации суперцикла, не ждёт
void stream_task_handle(void) {
  if (state != STREAM_STATE_RUN) {
    return;
  }
  uint32_t samples_in_buffer = 0;
  const uint8_t *buf = platform_stream_next(&samples_in_buffer);
  if (buf == NULL) {
    // Буфер ещё не готов
    return;
  }
  // Формируем заголовок кадра
  stream_header_t header;
  header.sync_word = STREAM_SYNC_WORD;
  header.number = frame_number;
  header.count = (uint16_t)samples_in_buffer;
  // Вычисляем размер данных в байтах
  uint32_t bytes_to_send = 0;
  if (bit_depth == 8) {
    bytes_to_send = samples_in_buffer; // 1 байт на отсчёт
  } else if (bit_depth == 16) {
    bytes_to_send = samples_in_buffer * 2; // 2 байта на отсчёт
  }

  // Отправляем кадр через callback
  send_frame(&header, buf, bytes_to_send);

  // Освобождаем буфер в platform (теперь DMA может его перезаписывать)
  platform_stream_release();

  // Обновляем счётчики
  frame_number++;
  frames_sent++;
  samples_sent += samples_in_buffer;
}

uint32_t stream_task_get_frames(void) { return frames_sent; }

uint32_t stream_task_get_samples(void) { return samples_sent; }

uint32_t stream_task_get_overruns(void) { return platform_stream_overruns(); }
