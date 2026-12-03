#include "device/device.h"
#include "logic/api/api-commands.h"
#include "logic/block-task/block-task.h"
#include "logic/button-task/button-task.h"
#include "logic/edge-task/edge-task.h"
#include "logic/led-task/led-task.h"
#include "logic/pi-task/pi-task.h"
#include "logic/uart-task/uart-task.h"
#include "profiling/profiling.h"
#include "stdio-text-protocol/stdio-text-protocol.h"
#include "systime/systime.h"
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// строка команды text: ровно 32 символа, столько же мест в очереди приёма
static const char text_line[] = "0123456789ABCDEFGHIJKLMNOPQRSTUV";

// предел длины строки для echo: столько держит очередь приёма
#define ECHO_MAX 32

// блок команды block — 64 байта, вдвое длиннее очереди приёма
#define BLOCK_SIZE 64

// осциллограмма команды scope: блок АЦП на 8,2 мс и текст, который
// помещается в него на самой медленной скорости
#define SCOPE_SAMPLES PLATFORM_BLOCK_MAX
#define SCOPE_BAUD_MIN 9600
#define SCOPE_TEXT_MAX 4

static uint8_t block_data[BLOCK_SIZE];
static const char *block_mode;

// принятое UART1: печатает его функция блока, когда захват кончился
static uint8_t scope_rx_data[SCOPE_TEXT_MAX];
static size_t scope_rx_size;
static uint32_t scope_rx_errors;
static uint32_t scope_baud;

// функция результата обмена: только запоминает, UART0 должен успеть
// передать раньше, чем АЦП закончит блок
static void print_scope_rx(const uint8_t *data, size_t size, uint32_t errors) {
  if (size > SCOPE_TEXT_MAX) {
    size = SCOPE_TEXT_MAX;
  }
  memcpy(scope_rx_data, data, size);
  scope_rx_size = size;
  scope_rx_errors = errors;
}

// функция результата захвата: блок готов, печатаем осциллограмму
static void print_scope(const uint16_t *samples, uint32_t count,
                        uint32_t time_us) {
  // терминал живёт на 115 200: сначала возвращаем скорость обоим модулям,
  // printf через UART0 пойдёт на ней
  platform_uart_baud_set(PLATFORM_UART0, 115200);
  platform_uart_baud_set(PLATFORM_UART1, 115200);

  printf("scope: %u samples, %u Hz, %u baud, uart1 ", (unsigned)count,
         (unsigned)PLATFORM_SAMPLE_RATE_HZ, (unsigned)scope_baud);
  for (size_t i = 0; i < scope_rx_size; i++) {
    printf("%c",
           isprint((unsigned char)scope_rx_data[i]) ? scope_rx_data[i] : '.');
  }
  printf(" err: ");
  if (scope_rx_errors == 0) {
    printf("none");
  } else {
    if (scope_rx_errors & PLATFORM_UART_FE)
      printf("FE ");
    if (scope_rx_errors & PLATFORM_UART_PE)
      printf("PE ");
    if (scope_rx_errors & PLATFORM_UART_BE)
      printf("BE ");
    if (scope_rx_errors & PLATFORM_UART_OE)
      printf("OE ");
  }
  printf("\n");

  for (uint32_t i = 0; i < count; i++) {
    printf("%u", samples[i]);
    if (i % 16 == 15 || i + 1 == count) {
      printf("\n");
    } else {
      printf(" ");
    }
  }
  printf("scope: end\n");
}

static void print_block(const uint8_t *data, size_t size, uint32_t errors) {
  // обмен кончился: прерывание приёма больше не нужно
  platform_uart_rx_irq_set(false);

  // match -> байты есть и совпадают с первыми байтами блока
  bool match = size > 0 && memcmp(data, block_data, size) == 0;
  printf("block %s: %u/64 %s, err: ", block_mode, (unsigned)size,
         match ? "match" : "mismatch");
  if (errors == 0) {
    printf("none");
  } else {
    if (errors & PLATFORM_UART_FE)
      printf("FE ");
    if (errors & PLATFORM_UART_PE)
      printf("PE ");
    if (errors & PLATFORM_UART_BE)
      printf("BE ");
    if (errors & PLATFORM_UART_OE)
      printf("OE ");
  }
  printf("\n");
}

static void print_echo(const uint8_t *data, size_t size, uint32_t errors) {
  // байты подряд, непечатные (isprint() == 0) — точкой
  printf("rx: ");
  for (size_t i = 0; i < size; i++) {
    printf("%c", isprint((unsigned char)data[i]) ? (char)data[i] : '.');
  }
  printf(" err: ");
  if (errors == 0) {
    printf("none");
  } else {
    if (errors & PLATFORM_UART_FE)
      printf("FE ");
    if (errors & PLATFORM_UART_PE)
      printf("PE ");
    if (errors & PLATFORM_UART_BE)
      printf("BE ");
    if (errors & PLATFORM_UART_OE)
      printf("OE ");
  }
  printf("\n");
}

static void print_text(const uint8_t *data, size_t size, uint32_t errors) {
  printf("text: %u chars ", (unsigned)size);
  for (size_t i = 0; i < size; i++) {
    printf("%c", isprint((unsigned char)data[i]) ? (char)data[i] : '.');
  }
  printf(" err: ");
  if (errors == 0) {
    printf("none");
  } else {
    if (errors & PLATFORM_UART_FE)
      printf("FE ");
    if (errors & PLATFORM_UART_PE)
      printf("PE ");
    if (errors & PLATFORM_UART_BE)
      printf("BE ");
    if (errors & PLATFORM_UART_OE)
      printf("OE ");
  }
  printf("\n");
}

static void print_rx_line(const char *prefix, const uint8_t *data, size_t size,
                          uint32_t errors) {
  printf("%s: ", prefix);
  for (size_t i = 0; i < size; i++) {
    printf("%c", isprint((unsigned char)data[i]) ? (char)data[i] : '.');
  }
  printf(" err: ");
  if (errors == 0) {
    printf("none");
  } else {
    if (errors & PLATFORM_UART_FE)
      printf("FE ");
    if (errors & PLATFORM_UART_PE)
      printf("PE ");
    if (errors & PLATFORM_UART_BE)
      printf("BE ");
    if (errors & PLATFORM_UART_OE)
      printf("OE ");
  }
  printf("\n");
}

// обратный обмен: то, что пришло из UART0, уходит через UART1 назад
static void print_link_back(const uint8_t *data, size_t size, uint32_t errors) {
  print_rx_line("1->0", data, size, errors);
}

// прямой обмен: напечатали, что пришло в UART1, и запустили обратно
static void print_link_forth(const uint8_t *data, size_t size,
                             uint32_t errors) {
  print_rx_line("0->1", data, size, errors);

  // uart_task_start() копирует данные к себе сразу, так что указатель data
  // успевает сработать, хотя массив rx_data в uart-task живёт до выхода
  if (!uart_task_start(PLATFORM_UART1, PLATFORM_UART0, data, size,
                       print_link_back)) {
    printf("error: uart is busy\n");
  }
}

//----------------------------- parsing ------------------------------------

// Целое число со знаком из десятичной записи. false -> в записи не только
// необязательный минус и цифры, или число не помещается в int32_t.
static bool parse_i32(const char *text, int32_t *value) {
  // после минуса должны быть цифры: один "-" — это не число
  const char *digits = (text[0] == '-') ? text + 1 : text;
  if (!isdigit((unsigned char)digits[0])) {
    return false;
  }

  char *end;
  errno = 0;
  long number = strtol(text, &end, 10);

  // после числа остались символы или число не поместилось
  if (*end != '\0' || errno == ERANGE || number < INT32_MIN ||
      number > INT32_MAX) {
    return false;
  }

  *value = (int32_t)number;
  return true;
}

// Число без знака из десятичной записи. false -> в записи не только цифры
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

// слово в значение перечисления; false -> слово не none, even, odd
static bool parse_parity(const char *word, platform_parity_t *parity) {
  if (strcmp(word, "none") == 0) {
    *parity = PLATFORM_PARITY_NONE;
  } else if (strcmp(word, "even") == 0) {
    *parity = PLATFORM_PARITY_EVEN;
  } else if (strcmp(word, "odd") == 0) {
    *parity = PLATFORM_PARITY_ODD;
  } else {
    return false;
  }
  return true;
}
//--------------------------------------------------------------------------

// печать результата замера: её вызывает задача edge-task в конце замера
static void print_edge(platform_line_mode_t mode, bool ok, uint32_t rise_us,
                       uint32_t fall_us) {
  const char *name = (mode == PLATFORM_LINE_PUSH_PULL) ? "pp" : "od";
  if (!ok) {
    printf("edge %s: timeout\n", name);
    return;
  }
  printf("edge %s: rise %.1f ms, fall %.1f ms\n", name, rise_us / 1000.0f,
         fall_us / 1000.0f);
}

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

static void cmd_edge(const command_t *command) {
  platform_line_mode_t mode;

  if (command->argc != 2) {
    printf("error: usage edge pp|od\n");
    return;
  }
  if (strcmp(command->argv[0], "pp") == 0) {
    mode = PLATFORM_LINE_PUSH_PULL;
  } else if (strcmp(command->argv[0], "od") == 0) {
    mode = PLATFORM_LINE_OPEN_DRAIN;
  } else {
    printf("error: usage edge pp|od\n");
    return;
  }
  if (!edge_task_start(mode, print_edge)) {
    printf("error: edge is busy\n");
    return;
  }
}

static void cmd_echo(const command_t *command) {
  if (command->argc != 2) {
    printf("error: usage echo <text>\n");
    return;
  }
  if (strlen(command->argv[0]) > ECHO_MAX) {
    printf("error: text longer than 32\n");
    return;
  }
  if (!uart_task_start(PLATFORM_UART0, PLATFORM_UART0,
                       (const uint8_t *)command->argv[0],
                       strlen(command->argv[0]), print_echo)) {
    printf("error: uart is busy\n");
    return;
  }
}

static void cmd_loop(const command_t *command) {
  if (command->argc != 2) {
    printf("error: usage loop internal|pins\n");
    return;
  }
  if (strcmp(command->argv[0], "internal") == 0) {
    platform_uart_loop_set(true);
  } else if (strcmp(command->argv[0], "pins") == 0) {
    platform_uart_loop_set(false);
  } else {
    printf("error: usage loop internal|pins\n");
    return;
  }
  printf("loop: %s\n", command->argv[0]);
}

static void cmd_baud_shift(const command_t *command) {
  int32_t percent;
  if (command->argc != 2 || !parse_i32(command->argv[0], &percent)) {
    printf("error: usage baud_shift <percent>\n");
    return;
  }
  if (percent < -50 || percent > 50) {
    printf("error: percent must be -50..50\n");
    return;
  }

  // скорость UART1, UART0 остаётся приёмником на 115207 бит/с
  uint32_t baud = (uint32_t)((uint64_t)115200 * (100 + percent) / 100);
  uint32_t actual = platform_uart_baud_set(PLATFORM_UART1, baud);
  printf("baud_shift: uart1 %u baud\n", (unsigned)actual);
}

static void cmd_text(const command_t *command) {
  if (command->argc != 1) {
    printf("error: usage text\n");
    return;
  }
  if (!uart_task_start(PLATFORM_UART1, PLATFORM_UART0,
                       (const uint8_t *)text_line, sizeof(text_line) - 1,
                       print_text)) {
    printf("error: uart is busy\n");
  }
}

static void cmd_link(const command_t *command) {
  if (command->argc != 2) {
    printf("error: usage link <text>\n");
    return;
  }
  if (strlen(command->argv[0]) > ECHO_MAX) {
    printf("error: text longer than 32\n");
    return;
  }
  if (!uart_task_start(PLATFORM_UART0, PLATFORM_UART1,
                       (const uint8_t *)command->argv[0],
                       strlen(command->argv[0]), print_link_forth)) {
    printf("error: uart is busy\n");
  }
}

static void cmd_parity(const command_t *command) {
  platform_parity_t rx_parity;
  platform_parity_t tx_parity;

  if (command->argc != 3 || !parse_parity(command->argv[0], &rx_parity) ||
      !parse_parity(command->argv[1], &tx_parity)) {
    printf("error: usage parity none|even|odd none|even|odd\n");
    return;
  }

  // первый аргумент — приёмник строки text, второй — передатчик
  platform_uart_parity_set(PLATFORM_UART0, rx_parity);
  platform_uart_parity_set(PLATFORM_UART1, tx_parity);

  printf("parity: uart0 %s, uart1 %s\n", command->argv[0], command->argv[1]);
}

static void cmd_block(const command_t *command) {
  bool irq;

  if (command->argc != 2) {
    printf("error: usage block irq|poll\n");
    return;
  }
  if (strcmp(command->argv[0], "irq") == 0) {
    irq = true;
  } else if (strcmp(command->argv[0], "poll") == 0) {
    irq = false;
  } else {
    printf("error: usage block irq|poll\n");
    return;
  }

  // блок 64 байта, каждый равен своему номеру
  for (size_t i = 0; i < BLOCK_SIZE; i++) {
    block_data[i] = (uint8_t)i;
  }

  platform_uart_rx_irq_set(irq);
  block_mode = irq ? "irq" : "poll";

  if (!uart_task_start(PLATFORM_UART1, PLATFORM_UART0, block_data, BLOCK_SIZE,
                       print_block)) {
    // задача не приняла обмен -> прерывание убираем обратно
    platform_uart_rx_irq_set(false);
    printf("error: uart is busy\n");
  }
}

static void cmd_scope(const command_t *command) {
  uint32_t baud;
  // argc считает и имя команды: scope + скорость + текст = 3
  if (command->argc != 3 || !parse_u32(command->argv[0], &baud) ||
      baud < SCOPE_BAUD_MIN || baud > 115200) {
    printf("error: usage scope <baud> <text>\n");
    return;
  }
  size_t len = strlen(command->argv[1]);
  if (len == 0 || len > SCOPE_TEXT_MAX) {
    printf("error: usage scope <baud> <text>\n");
    return;
  }

  // скорость обоим модулям, чтобы передатчик и приёмник совпадали
  scope_baud = baud;
  platform_uart_baud_set(PLATFORM_UART0, baud);
  platform_uart_baud_set(PLATFORM_UART1, baud);

  if (!block_task_start(SCOPE_SAMPLES, print_scope)) {
    // захват не начат: терминал ждёт ответа на 115 200
    platform_uart_baud_set(PLATFORM_UART0, 115200);
    platform_uart_baud_set(PLATFORM_UART1, 115200);
    printf("error: adc busy\n");
    return;
  }

  // передача начинается на той же итерации суперцикла, что и захват:
  // уровень покоя на графике будет коротким, десяток отсчётов
  if (!uart_task_start(PLATFORM_UART0, PLATFORM_UART1,
                       (const uint8_t *)command->argv[1], len,
                       print_scope_rx)) {
    printf("error: uart is busy\n");
  }
}

//--------------------------------------------------------------------------
const api_command_t api_commands[] = {
    {"info", "device passport", cmd_info},
    {"uptime", "time since reset", uptime},
    {"profiling", "show all running stopwatches", profiling},
    {"profiling_reset", "reset all running stopwatches", profiling_reset_cmd},
    {"led_enable", "switch on led", led_enable},
    {"led_disable", "switch off led", led_disable},
    {"led_blink", "start led blinking", led_blink},
    {"led_period", "sets period of led blinking", led_period},
    {"button", "show button state", button},
    {"pi_start", "starts calculate pi", pi_start},
    {"pi", "show result of pi calculation or state", pi},
    {"edge", "rise and fall of the RC line: edge pp|od", cmd_edge},
    {"loop", "UART0 loopback: loop internal|pins", cmd_loop},
    {"echo", "text through UART0 and back: echo <text>", cmd_echo},
    {"link", "text from UART0 to UART1 and back: link <text>", cmd_link},
    {"baud_shift", "shift UART1 baud rate: baud_shift <percent>",
     cmd_baud_shift},
    {"text", "32 characters from UART1 to UART0", cmd_text},
    {"parity", "parity of UART0 and UART1: parity <rx> <tx>", cmd_parity},
    {"block", "64 bytes from UART1 to UART0: block irq|poll", cmd_block},
    {"scope", "UART0 line on ADC: scope <baud> <text>", cmd_scope},

};

const uint32_t api_command_count =
    (sizeof(api_commands) / sizeof(api_commands[0]));
