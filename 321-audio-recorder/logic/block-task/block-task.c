#include "logic/block-task/block-task.h"
#include "platform/platform.h"
#include <stddef.h>
#include <stdint.h>

// состояние задачи
static block_task_callback_t cap_results = NULL;
static uint32_t counts = 0;

bool block_task_start(uint32_t count, block_task_callback_t on_block) {
  // АЦП занят
  if (platform_adc_busy()) {
    return false;
  }

  // 2. Блок больше, чем помещается в буфер
  if (count > PLATFORM_BLOCK_MAX) {
    return false;
  }

  // 3. Пытаемся запустить захват через DMA.
  // Если platform его не начал (вернул false) — тоже отказываемся.
  if (!platform_block_start(count)) {
    return false;
  }

  // Захват пошёл: запоминаем число отсчётов и функцию
  counts = count;
  cap_results = on_block;
  return true;
}

void block_task_handle(void) {
  // копируем указатель на колбэк в локальную переменную
  block_task_callback_t cb = cap_results;

  // функции нет или блок ещё не готов.
  if (cb == NULL || !platform_block_done()) {
    return;
  }

  // «Забыть функцию»: обнуляем глобальный указатель, чтобы колбэк
  // не сработал повторно на следующей итерации суперцикла.
  cap_results = NULL;

  // Вызваем её через локальную копию
  cb(platform_block_samples(), counts, platform_block_time_us());
}
