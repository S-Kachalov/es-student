#include "logic/button-task/button-task.h"
#include "systime/systime.h"
#include <stdint.h>
#include <stdio.h>

typedef enum {
  BUTTON_STATE_RELEASED,
  BUTTON_STATE_PRESSING,
  BUTTON_STATE_PRESSED,
  BUTTON_STATE_RELEASING,
} button_state_t;

typedef struct {
  platform_button_t pin;
  button_state_t state;
  uint32_t press_count;
  uint64_t start_time_us;   // время для подавления дребезга
  uint64_t press_time_us;   // время, когда кнопка перешла в «нажата»
  bool long_press_reported; // о долгом нажатии сообщаем один раз
  button_task_callback_t on_press;
  button_task_callback_t on_long_press;
} button_t;

static const uint32_t DEBOUNCE_US = 20000;

static const uint64_t LONG_PRESS_US =
    1000000; // порог долгого нажатия: 1 секунда

// Внутренний массив кнопок
static button_t pico_buttons[BUTTON_COUNT] = {
    {BUTTON_PIN_1, BUTTON_STATE_RELEASED, 0, 0, 0, false, NULL, NULL},
    {BUTTON_PIN_2, BUTTON_STATE_RELEASED, 0, 0, 0, false, NULL, NULL},
};

static button_t *button_find(platform_button_t pin) {
  for (uint32_t i = 0; i < BUTTON_COUNT; ++i) {
    if (pico_buttons[i].pin == pin) {
      return &pico_buttons[i];
    }
  }
  return NULL;
}

void button_task_handle(void) {
  uint64_t now_us = systime_us();

  for (uint32_t i = 0; i < BUTTON_COUNT; ++i) {
    button_t *btn = &pico_buttons[i];
    bool level = platform_button_read(btn->pin);

    switch (btn->state) {
    case BUTTON_STATE_RELEASED: {
      if (!level) {
        btn->state = BUTTON_STATE_PRESSING;
        btn->start_time_us = now_us;
      }
      break;
    }

    case BUTTON_STATE_PRESSING: {
      if (level) {
        btn->state = BUTTON_STATE_RELEASED;
      } else if (systime_period_elapsed(&btn->start_time_us, DEBOUNCE_US)) {
        btn->state = BUTTON_STATE_PRESSED;
        btn->press_count++;
        // запоминаем момент нажатия -> от него считаем секунду
        btn->press_time_us = now_us;
        btn->long_press_reported = false;
        // у кнопки без долгого действия нажатие сообщаем сразу,
        // как прежде; у первой после отпускания
        if (btn->on_long_press == NULL && btn->on_press != NULL) {
          btn->on_press();
        }
      }
      break;
    }

    case BUTTON_STATE_PRESSED: {
      if (level) {
        btn->state = BUTTON_STATE_RELEASING;
        btn->start_time_us = now_us;
      } else if (!btn->long_press_reported &&
                 systime_period_elapsed(&btn->press_time_us, LONG_PRESS_US)) {
        // удержание дольше секунды: сообщаем один раз, пока держат
        btn->long_press_reported = true;
        if (btn->on_long_press != NULL) {
          btn->on_long_press();
        }
      }
      break;
    }

    case BUTTON_STATE_RELEASING: {
      if (!level) {
        btn->state = BUTTON_STATE_PRESSED;
      } else if (systime_period_elapsed(&btn->start_time_us, DEBOUNCE_US)) {
        btn->state = BUTTON_STATE_RELEASED;
        // у кнопки с долгим действием короткое сообщаем здесь:
        // если долгого нажатия не случилось, это было короткое нажатие
        if (btn->on_long_press != NULL && !btn->long_press_reported &&
            btn->on_press != NULL) {
          btn->on_press();
        }
      }
      break;
    }
    }
  }
}

void button_task_init(platform_button_t button, button_task_callback_t on_press,
                      button_task_callback_t on_long_press) {
  button_t *btn = button_find(button);
  if (btn != NULL) {
    btn->on_press = on_press;
    btn->on_long_press = on_long_press;
  }
}

bool button_task_is_pressed(platform_button_t button) {
  button_t *btn = button_find(button);
  if (btn == NULL) {
    return false;
  }
  return btn->state == BUTTON_STATE_PRESSED;
}

uint32_t button_task_get_press_count(platform_button_t button) {
  button_t *btn = button_find(button);
  if (btn == NULL) {
    return false;
  }
  return btn->press_count;
}
