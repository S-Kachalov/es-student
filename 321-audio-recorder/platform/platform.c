#include "platform/platform.h"
#include "hardware/adc.h"
#include "pico/stdlib.h"
#include <stdint.h>

static const uint32_t BUTTON_PIN = 15;

static repeating_timer_t blink_timer;
static bool blink_running;
static volatile bool blink_on;
static volatile uint32_t blink_toggles;

// кто сейчас работает с АЦП; меняют и функции, и обработчики прерываний
typedef enum {
  ADC_FREE,
  ADC_CAPTURE,
} adc_user_t;

static volatile adc_user_t adc_user;

static repeating_timer_t capture_timer;
static uint16_t capture_samples[PLATFORM_CAPTURE_MAX];
static uint32_t capture_times[PLATFORM_CAPTURE_MAX];
static uint32_t capture_count;
static uint32_t capture_period_us;
static volatile uint32_t capture_index;
static volatile uint32_t capture_handler_us;
static bool capture_done = false;

// вход АЦП: вывод GP26, канал 0
#define ADC_PIN 26
#define ADC_CHANNEL 0

// опорное напряжение АЦП на плате Pico и число уровней 12-разрядного кода
#define ADC_VREF_V 3.3f
#define ADC_LEVELS 4096

// встроенный датчик температуры — канал 4
#define ADC_TEMP_CHANNEL 4

// вывод, через резистор заряжающий конденсатор RC-цепи
#define CHARGE_PIN 22

// запускает стандартный ввод-вывод и настраивает выводы
void platform_init(void) {
  gpio_init(BUTTON_PIN);
  gpio_set_dir(BUTTON_PIN, GPIO_IN);
  gpio_pull_up(BUTTON_PIN);

  gpio_init(PICO_DEFAULT_LED_PIN);
  gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);

  gpio_init(CHARGE_PIN);
  gpio_set_dir(CHARGE_PIN, GPIO_OUT);
  gpio_pull_down(CHARGE_PIN);

  stdio_init_all();

  adc_init();
  adc_gpio_init(ADC_PIN);
  adc_set_temp_sensor_enabled(true);
}

void platform_led_set(bool on) { gpio_put(PICO_DEFAULT_LED_PIN, on); }

bool platform_led_get(void) { return gpio_get(PICO_DEFAULT_LED_PIN); }

bool platform_button_read(void) { return gpio_get(BUTTON_PIN); }

float platform_voltage_read(void) {
  adc_select_input(ADC_CHANNEL);
  return adc_read() * ADC_VREF_V / ADC_LEVELS;
}

float platform_temp_read(void) {
  adc_select_input(ADC_TEMP_CHANNEL);
  return 27 - ((adc_read() * ADC_VREF_V / ADC_LEVELS) - 0.706) / 0.001721;
}

void platform_charge_set(bool on) {
  if (on) {
    gpio_put(CHARGE_PIN, true);
  } else {
    gpio_put(CHARGE_PIN, false);
  }
}

// обработчик будильника индикатора
static bool on_blink(repeating_timer_t *timer) {
  blink_on = !blink_on;
  gpio_put(PICO_DEFAULT_LED_PIN, blink_on);
  blink_toggles++;

  // true — вызвать снова через тот же период
  return true;
}

bool platform_blink_start(uint32_t period_ms) {
  if (period_ms < 10 || period_ms > 60000) {
    return false;
  }

  platform_blink_stop();
  blink_toggles = 0;

  // минус перед периодом — отсчитывать от начала прошлого вызова
  blink_running =
      add_repeating_timer_ms(-(int32_t)period_ms, on_blink, NULL, &blink_timer);
  return blink_running;
}

uint32_t platform_blink_stop(void) {
  if (blink_running) {
    cancel_repeating_timer(&blink_timer);
    blink_running = false;
  }

  blink_on = false;
  gpio_put(PICO_DEFAULT_LED_PIN, 0);
  return blink_toggles;
}

// обработчик будильника захвата: время и отсчёт, затем время своей работы
static bool on_capture(repeating_timer_t *timer) {
  uint32_t start_us = time_us_32();
  capture_times[capture_index] = start_us;
  capture_samples[capture_index] = adc_read();
  capture_index++;
  capture_handler_us += time_us_32() - start_us;

  if (capture_index < capture_count) {
    return true;
  }

  // захват окончен: АЦП свободен, будильник снимается
  adc_user = ADC_FREE;
  capture_done = true; // захват окончен: данные готовы
  return false;
}

bool platform_capture_start(uint32_t count, uint32_t period_us) {
  if (adc_user != ADC_FREE || count == 0 || count > PLATFORM_CAPTURE_MAX ||
      period_us == 0) {
    return false;
  }

  adc_select_input(ADC_CHANNEL);
  capture_count = count;
  capture_period_us = period_us;
  capture_index = 0;
  capture_handler_us = 0;
  capture_done = false; // старт: прежние данные больше не актуальны
  adc_user = ADC_CAPTURE;

  if (!add_repeating_timer_us(-(int64_t)period_us, on_capture, NULL,
                              &capture_timer)) {
    adc_user = ADC_FREE;
    return false;
  }
  return true;
}

bool platform_adc_busy(void) { return adc_user; }

bool platform_capture_done(void) { return capture_done; }

void platform_capture_get(platform_capture_t *capture) {
  capture->samples = capture_samples;
  capture->count = capture_count;
  capture->period_us = capture_period_us;

  if (capture_count < 2) {
    capture->min_interval_us = 0;
    capture->max_interval_us = 0;
    capture->handler_percent = 0.0f;
    return;
  }

  capture->min_interval_us = UINT32_MAX;
  capture->max_interval_us = 0;
  for (uint32_t k = 1; k < capture_count; k++) {
    uint32_t diff = capture_times[k] - capture_times[k - 1];
    if (diff < capture->min_interval_us) {
      capture->min_interval_us = diff;
    }
    if (diff > capture->max_interval_us) {
      capture->max_interval_us = diff;
    }
  }

  uint32_t total_us = capture_times[capture_count - 1] - capture_times[0];
  capture->handler_percent =
      (float)capture_handler_us / (float)total_us * 100.0f;
}
