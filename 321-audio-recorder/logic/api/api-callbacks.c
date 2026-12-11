#include "device/device.h"
#include "logic/api/api-commands.h"
#include "logic/block-task/block-task.h"
#include "logic/button-task/button-task.h"
#include "logic/led-task/led-task.h"
#include "logic/pi-task/pi-task.h"
#include "logic/stream-task/stream-task.h"
#include "logic/telemetry-task/telemetry-task.h"
#include "platform/platform.h"
#include "profiling/profiling.h"
#include "stdio-text-protocol/stdio-text-protocol.h"
#include "systime/systime.h"
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

// период индикатора записи во время потока
#define STREAM_BLINK_PERIOD_MS 250

// окно mic_level по умолчанию и окно mic_bias
#define MIC_DEFAULT_WINDOW_MS 100

// окно mic_bias в отсчётах: 100 мс по 44,1 кГц
#define MIC_BIAS_SAMPLES                                                       \
  ((uint32_t)((uint64_t)MIC_DEFAULT_WINDOW_MS * PLATFORM_SAMPLE_RATE_HZ / 1000))

//============================================================================================//

// Число без знака из десятичной записи. false — в записи не только цифры
// или число не помещается в uint32_t.
static bool parse_u32(const char *text, uint32_t *value) {
  // strtoul приняла бы и знак: из "-1" получилось бы 4294967295
  if (!isdigit((unsigned char)text[0])) {
    return false;
  }

  char *end;
  errno = 0;
  unsigned long number = strtoul(text, &end, 10);

  // после числа остались символы или число не поместилось
  if (*end != '\0' || errno == ERANGE || number > UINT32_MAX) {
    return false;
  }

  *value = (uint32_t)number;
  return true;
}

void api_print_telemetry(const telemetry_record_t *record) {
  if (telemetry_task_get_state() == TELEMETRY_STATE_RUN) {
    printf("tm: %llu %.3f %.1f\n", record->time_us, record->voltage_v,
           record->temp_c);
  } else {
    return;
  }
}

void api_send_frame(const stream_header_t *header, const uint8_t *data,
                    uint32_t bytes) {
  // байты заголовка и отсчётов как они лежат в памяти
  platform_write(header, sizeof(*header));
  platform_write(data, bytes);
}

// среднее и отклонение от среднего в кодах АЦП: среднеквадратичное и наибольшее
static void block_stats(const uint16_t *samples, uint32_t count, float *mean,
                        float *rms, float *peak) {
  uint32_t sum = 0;
  for (uint32_t i = 0; i < count; i++) {
    sum += samples[i];
  }
  int32_t center = (int32_t)(sum / count);

  // в целых числах: в float на 8192 отсчётах ядро считало бы в 24 раза дольше
  uint64_t squares = 0;
  uint32_t largest = 0;
  for (uint32_t i = 0; i < count; i++) {
    int32_t deviation = (int32_t)samples[i] - center;
    uint32_t size = deviation < 0 ? -deviation : deviation;
    squares += (uint64_t)(deviation * deviation);
    if (size > largest) {
      largest = size;
    }
  }

  *mean = (float)sum / count;
  *rms = sqrtf((float)squares / count);
  *peak = (float)largest;
}

static void print_mic_bias(const uint16_t *samples, uint32_t count,
                           uint32_t time_us) {
  float mean, rms, peak;
  block_stats(samples, count, &mean, &rms, &peak);
  printf("mic: bias %.3f V\n", platform_adc_volts(mean));
}

static void print_mic_level(const uint16_t *samples, uint32_t count,
                            uint32_t time_us) {
  float mean, rms, peak;
  block_stats(samples, count, &mean, &rms, &peak);
  uint32_t window_ms =
      (uint32_t)((uint64_t)count * 1000 / PLATFORM_SAMPLE_RATE_HZ);
  printf("mic: level %.1f mV rms, peak %.1f mV, %u ms\n",
         platform_adc_volts(rms) * 1000.0f, platform_adc_volts(peak) * 1000.0f,
         (unsigned)window_ms);
}

// запуск захвата блока общий для dma_cap, mic_bias и mic_level;
// пока идёт телеметрия или задача не приняла захват — АЦП занят
static void start_block(uint32_t count, block_task_callback_t callback) {
  if (platform_adc_busy() || telemetry_task_get_state() ||
      !block_task_start(count, callback)) {
    printf("error: adc busy\n");
    return;
  }
}

//============================================================================================//

static void cmd_info(const command_t *command) {
  // печатаем паспорт устройства
  device_info_t info;
  device_get_info(&info);
  printf("name: %s\n", info.name);
  printf("version: %s\n", info.version);
  printf("project: %s\n", info.project);
  printf("repo: %s\n", info.repo);
  printf("board: %s\n", info.board);
  printf("serial: %s\n", info.serial);
  printf("chip: manufacturer 0x%03x, part 0x%04x, revision %u\n",
         (unsigned)info.manufacturer, (unsigned)info.part,
         (unsigned)info.revision);
  printf("pico-sdk: %s\n", info.sdk_version);
}

static void profiling(const command_t *command) {
  if (!PROFILING_ENABLED) {
    printf("profiling is disabled in this build\n");
    return;
  }
  for (int i = 0; i < STOPWATCH_COUNT; i++) {
    profiling_result_t res;
    if (profiling_get(i, &res)) {
      if (res.count == 0) {
        // Если замеров не было, среднее не считаем, чтобы не делить на 0
        printf("%-10s count %-10u mean 0.00 us  max 0 us\n", res.name,
               (unsigned)res.count);
      } else {
        float mean_us = (float)res.sum_us / (float)res.count;
        printf("%-10s count %-10u mean %.2f us  max %u us\n", res.name,
               (unsigned)res.count, mean_us, (unsigned)res.max_us);
      }
    }
  }
}

static void profiling_reset_cmd(const command_t *command) {
  profiling_reset();
  printf("profiling reset\n");
}

static void uptime(const command_t *command) {
  printf("uptime: %u ms\n", (unsigned)systime_ms());
}

static void led_enable(const command_t *command) {
  led_task_set_state(LED_STATE_ON);
  printf("led: %s, period %u ms\n", "on",
         ((unsigned)led_task_get_period_ms() / 1000));
}

static void led_disable(const command_t *command) {
  led_task_set_state(LED_STATE_OFF);
  printf("led: %s, period %u ms\n", "off",
         ((unsigned)led_task_get_period_ms() / 1000));
}

static void led_blink(const command_t *command) {
  led_task_set_state(LED_STATE_BLINK);
  printf("led: %s, period %u ms\n", "blink",
         ((unsigned)led_task_get_period_ms() / 1000));
}

static void led_period(const command_t *command) {
  uint32_t period;
  if (command->argc != 2 || !parse_u32(command->argv[0], &period)) {
    printf("error: usage led_period <period_ms>\n");
    return;
  }
  if (period == 0) {
    printf("error: period_ms must be greater than 0\n");
    return;
  }
  led_task_set_period_ms(period);
  switch (led_task_get_state()) {
  case LED_STATE_OFF:
    printf("led: %s, period %u ms\n", "off",
           ((unsigned)led_task_get_period_ms() / 1000));
    break;
  case LED_STATE_ON:
    printf("led: %s, period %u ms\n", "on",
           ((unsigned)led_task_get_period_ms() / 1000));
    break;
  case LED_STATE_BLINK:
    printf("led: %s, period %u ms\n", "blink",
           ((unsigned)led_task_get_period_ms() / 1000));
    break;
  }
}

static void button(const command_t *command) {
  if (button_task_is_pressed()) {
    printf("button: pressed, presses %u\n",
           (unsigned)button_task_get_press_count());
  } else {
    printf("button: released, presses %u\n",
           (unsigned)button_task_get_press_count());
  }
}

static void pi_start(const command_t *command) {
  uint32_t terms = PI_TERMS_DEFAULT;

  if (command->argc > 2 ||
      (command->argc == 2 && !parse_u32(command->argv[0], &terms))) {
    printf("error: usage pi_start [<terms>]\n");
    return;
  }
  if (terms == 0) {
    printf("error: terms must be greater than 0\n");
    return;
  }
  if (!pi_task_start(terms)) {
    printf("error: pi is busy\n");
    return;
  }
  printf("pi: started, %u terms\n", (unsigned)terms);
}

static void pi(const command_t *command) {
  double value;
  uint64_t ms;

  if (pi_task_get_result(&value, &ms)) {
    printf("pi: %.9f in %llu ms\n", value, (unsigned long long)ms);
    return;
  }
  switch (pi_task_get_state()) {
  case RUNNING:
    printf("pi: running\n");
    break;
  default: // NOT_STARTED и любое неизвестное состояние
    printf("pi: not started\n");
    break;
  }
}

static void cmd_get_voltage(const command_t *command) {
  if (platform_adc_busy()) {
    printf("error: adc busy\n");
    return;
  }
  printf("voltage: %.3f V\n", platform_voltage_read());
}

static void cmd_get_temp(const command_t *command) {
  if (platform_adc_busy()) {
    printf("error: adc busy\n");
    return;
  }
  printf("temp: %.1f C\n", platform_temp_read());
}

static void cmd_tm_start(const command_t *command) {
  uint32_t terms = TELEMETRY_DEFAULT_PERIOD_MS;

  if (command->argc > 2 ||
      (command->argc == 2 && !parse_u32(command->argv[0], &terms))) {
    printf("error: usage tm_start [<period_ms>]\n");
    return;
  }
  if (platform_adc_busy()) {
    printf("error: adc busy\n");
    return;
  }
  if (telemetry_task_start(terms)) {
    printf("error: period_ms must be at least 10\n");
    return;
  }
  printf("telemetry: started, period %u ms\n", (unsigned)terms);
}

static void cmd_tm_stop(const command_t *command) {
  telemetry_task_stop();
  printf("telemetry: stopped\n");
}

static void charge_on(const command_t *command) {
  platform_charge_set(true);
  printf("charge: on\n");
}

static void charge_off(const command_t *command) {
  platform_charge_set(false);
  printf("charge: off\n");
}

static void cmd_timer_blink_start(const command_t *command) {
  uint32_t period;
  if (command->argc != 2 || !parse_u32(command->argv[0], &period)) {
    printf("error: usage timer_blink_start <period_ms>\n");
    return;
  }
  if (!platform_blink_start(period)) {
    printf("error: period_ms must be 10..60000\n");
    return;
  }
  led_task_set_state(LED_STATE_OFF);
  printf("timer_blink: started, period %u ms\n", (unsigned)period);
}

static void cmd_timer_blink_stop(const command_t *command) {
  printf("timer_blink: stopped, %u toggles\n", (unsigned)platform_blink_stop());
}

static void cmd_cap_start(const command_t *command) {
  uint32_t period = 0;
  uint32_t counts = 0;
  if (command->argc != 3 || !parse_u32(command->argv[0], &counts) ||
      !parse_u32(command->argv[1], &period)) {
    printf("error: usage cap_start <N> <period_us>\n");
    return;
  }
  if (counts == 0 || counts > PLATFORM_CAPTURE_MAX || period < 10) {
    printf("error: N must be 1..2000, period_us at least 10\n");
    return;
  }
  if (telemetry_task_get_state() || platform_adc_busy()) {
    printf("error: adc busy\n");
    return;
  }
  platform_capture_start(counts, period);
  printf("capture: started, %u samples, period %u us\n", (unsigned)counts,
         (unsigned)period);
}

static void cmd_cap_dump(const command_t *command) {
  if (!platform_capture_done()) {
    printf("error: no capture\n");
    return;
  }
  platform_capture_t capture_results;
  platform_capture_get(&capture_results);
  printf("capture: %u samples, period %u us, interval %u..%u us, "
         "handler %.1f %%\n",
         (unsigned)capture_results.count, (unsigned)capture_results.period_us,
         (unsigned)capture_results.min_interval_us,
         (unsigned)capture_results.max_interval_us,
         capture_results.handler_percent);

  for (uint32_t i = 0; i < capture_results.count; i++) {
    if (i % 16 == 0) {
      printf("cap: ");
    }
    printf("%u ", capture_results.samples[i]);
    if (i % 16 == 15 || i == capture_results.count - 1) {
      printf("\n");
    }
  }
}

void print_dma_cap(const uint16_t *samples, uint32_t count, uint32_t time_us) {
  uint32_t min_val = samples[0];
  uint32_t max_val = samples[0];
  uint64_t sum_val = 0;

  for (uint32_t i = 0; i < count; ++i) {
    uint32_t val = samples[i];
    if (val < min_val) {
      min_val = val;
    }
    if (val > max_val) {
      max_val = val;
    }
    sum_val += val;
  }

  float mean = (float)sum_val / (float)count;

  // Ожидаемое время: count * 1000000 / PLATFORM_SAMPLE_RATE_HZ
  // Используем uint64_t для избежания переполнения при умножении
  uint64_t expected_us =
      ((uint64_t)count * 1000000ULL) / PLATFORM_SAMPLE_RATE_HZ;

  printf("dma_cap: %u samples in %u us, expected %u us, min %u max %u mean "
         "%.1f\n",
         (unsigned)count, (unsigned)time_us, (unsigned)expected_us,
         (unsigned)min_val, (unsigned)max_val, mean);
}

static void cmd_dma_cap(const command_t *command) {
  uint32_t counts;
  if (command->argc != 2 || !parse_u32(command->argv[0], &counts)) {
    printf("error: usage dma_cap <N>\n");
    return;
  }
  if (counts == 0 || counts > PLATFORM_BLOCK_MAX) {
    printf("error: N must be 1..8192\n");
    return;
  }
  start_block(counts, print_dma_cap);
}

static void cmd_stream_start(const command_t *command) {
  uint32_t bits = 16;
  if (command->argc > 1 ||
      (command->argc == 1 &&
       (!parse_u32(command->argv[0], &bits) || (bits != 8 && bits != 16)))) {
    printf("error: usage stream_start [8|16]\n");
    return;
  }
  if (!stream_task_start(bits) || telemetry_task_get_state()) {
    printf("error: adc busy\n");
    return;
  }
  printf("stream: started, 44100 Hz, %u bit\n", (unsigned)bits);
  platform_blink_start(STREAM_BLINK_PERIOD_MS);
  led_task_set_state(LED_STATE_OFF);
}

static void cmd_stream_stop(const command_t *command) {
  if (stream_task_get_state()) {
    stream_task_stop();
    platform_blink_stop();
  }
  printf("stream: stopped, %u frames, %u samples, %u overruns\n",
         (unsigned)stream_task_get_frames(),
         (unsigned)stream_task_get_samples(),
         (unsigned)stream_task_get_overruns());
}

static void cmd_generate_tone(const command_t *command) {
  uint32_t freq;
  if (command->argc != 2 || !parse_u32(command->argv[0], &freq)) {
    printf("error: usage generate_tone <Hz>\n");
    return;
  }
  if (!platform_tone_set(freq)) {
    printf("error: Hz must be 0 or 20..20000\n");
    return;
  }
  if (freq == 0) {
    printf("tone: off\n");
    return;
  } else {
    printf("tone: %u Hz\n", (unsigned)freq);
  }
}

static void cmd_hang(const command_t *command) {
  printf("hang: superloop stopped\n");

  // суперцикл больше не идёт, прерывания приходят как прежде
  while (1) {
  }
}

static void cmd_wdt_enable(const command_t *command) {
  uint32_t timeout;
  if (command->argc != 2 || !parse_u32(command->argv[0], &timeout)) {
    printf("error: usage wdt_enable <timeout_ms>\n");
    return;
  }
  if (!platform_watchdog_enable(timeout)) {
    printf("error: timeout_ms must be 1..8388\n");
    return;
  }
  printf("wdt: enabled, timeout %u ms\n", (unsigned)timeout);
}

static void cmd_reset_reason(const command_t *command) {
  uint32_t restarts;
  if (platform_watchdog_caused_reset(&restarts)) {
    printf("reset: watchdog, restarts %u\n", (unsigned)restarts);
  } else {
    printf("reset: other, restarts %u\n", (unsigned)restarts);
  }
}

static void cmd_mic_bias(const command_t *command) {
  start_block(MIC_BIAS_SAMPLES, print_mic_bias);
}

static void cmd_mic_level(const command_t *command) {
  uint32_t ms = MIC_DEFAULT_WINDOW_MS;

  if (command->argc > 2 ||
      (command->argc == 2 && !parse_u32(command->argv[0], &ms))) {
    printf("error: usage mic_level [<ms>]\n");
    return;
  }

  // аргумент может быть любым, произведение считается только в uint64_t
  uint64_t count = (uint64_t)ms * PLATFORM_SAMPLE_RATE_HZ / 1000;
  if (count == 0 || count > PLATFORM_BLOCK_MAX) {
    printf("error: ms must be 1..185\n");
    return;
  }

  start_block((uint32_t)count, print_mic_level);
}
//============================================================================================//

const api_command_t api_commands[] = {
    {"info", "device passport", cmd_info},
    {"uptime", "time since reset", uptime},
    {"profiling", "show all running stopwatches", profiling},
    {"profiling_reset", "reset all running stopwatches", profiling_reset_cmd},
    {"led_enable", "switch on led", led_enable},
    {"led_disable", "switch off led", led_disable},
    {"led_blink", "start led blinking", led_blink},
    {"led_period", "sets period of led blinkiking", led_period},
    {"button", "show button state", button},
    {"pi_start", "starts calculate pi", pi_start},
    {"pi", "show result of pi calculation or state", pi},
    {"get_voltage", "voltage on GP26, ADC input 0", cmd_get_voltage},
    {"get_temp", "chip temperature, degrees Celsius", cmd_get_temp},
    {"tm_start", "starts sending telemetry", cmd_tm_start},
    {"tm_stop", "stops sending telemetry", cmd_tm_stop},
    {"charge_on", "starts charging of capacitor", charge_on},
    {"charge_off", "stops charging of capacitor", charge_off},
    {"timer_blink_start", "blink led by timer: timer_blink_start <period_ms>",
     cmd_timer_blink_start},
    {"timer_blink_stop", "stop timer blink, number of toggles",
     cmd_timer_blink_stop},
    {"cap_start", "starts adc capture", cmd_cap_start},
    {"cap_dump", "prints adc capture results", cmd_cap_dump},
    {"dma_cap", "starts adc capture with DMA", cmd_dma_cap},
    {"stream_start", "starts adc capture with DMA", cmd_stream_start},
    {"stream_stop", "starts adc capture with DMA", cmd_stream_stop},
    {"generate_tone", "generates tone by PWM", cmd_generate_tone},
    {"hang", "stops superloop", cmd_hang},
    {"wdt_enable", "enables watchdog timer", cmd_wdt_enable},
    {"reset_reason", "shows reason of MCU reset", cmd_reset_reason},
    {"mic_bias", "microphone signal DC bias", cmd_mic_bias},
    {"mic_level", "microphone signal level: mic_level [<ms>]", cmd_mic_level},
};

const uint32_t api_command_count =
    (sizeof(api_commands) / sizeof(api_commands[0]));
