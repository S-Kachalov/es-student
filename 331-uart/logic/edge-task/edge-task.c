#include "logic/edge-task/edge-task.h"
#include "systime/systime.h"
#include <stddef.h>
#include <stdbool.h>

#define EMPTY_V 0.05f
#define RISE_V 2.0f
#define FULL_V 3.2f
#define FALL_V 1.3f
#define TIMEOUT_US 2000000

typedef enum{
	STATE_IDLE,
    STATE_DISCHARGE,
    STATE_RISE,
    STATE_CHARGE,
    STATE_FALL,
}task_state_t;

static task_state_t state = STATE_IDLE;
static platform_line_mode_t mode;
static edge_task_callback_t on_done = NULL;
static uint32_t phase_start;
static uint32_t rise_us;

// уровень на линии, начало фазы — сейчас, новое состояние
static void enter(bool level, task_state_t next) {
    platform_line_set(mode, level);
    phase_start = systime_us();
    state = next;
}

// сначала состояние IDLE, потом вызов функции результата
// так она может сразу запустить следующий замер
static void finish(bool ok, uint32_t rise, uint32_t fall) {
    state = STATE_IDLE;
    if (on_done != NULL) {
        on_done(mode, ok, rise, fall);
    }
}

bool edge_task_start(platform_line_mode_t m, edge_task_callback_t cb) {
    if (state != STATE_IDLE) {
        return false;
    }
    mode = m;
    on_done = cb;
    enter(false, STATE_DISCHARGE);
    return true;
}

void edge_task_handle(void) {
    if (state == STATE_IDLE) {
        return;
    }

    uint32_t now = systime_us();
    float voltage = platform_voltage_read(); // имя функции сверьте с вашим platform.h

    // каждая фаза ждёт своего порога не дольше 2 с
    if (now - phase_start > TIMEOUT_US) {
        finish(false, 0, 0);
        return;
    }

    switch (state) {
    case STATE_DISCHARGE:
        if (voltage < EMPTY_V) {
            rise_us = 0;
            enter(true, STATE_RISE); // единица на линии, начало отсчёта
        }
        break;

    case STATE_RISE:
        if (voltage > RISE_V) {
            rise_us = now - phase_start; // время фронта вверх запомнено
            state = STATE_CHARGE;        // линия остаётся единицей
        }
        break;

    case STATE_CHARGE:
        if (voltage > FULL_V) {
            enter(false, STATE_FALL); // ноль на линии, начало отсчёта вниз
        }
        break;

    case STATE_FALL:
        if (voltage < FALL_V) {
            finish(true, rise_us, now - phase_start);
        }
        break;

    default:
        break;
    }
}