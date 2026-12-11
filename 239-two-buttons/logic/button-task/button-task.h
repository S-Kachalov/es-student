#pragma once
#include "platform/platform.h"
#include <stdbool.h>
#include <stdint.h>

// функция, которую задача вызывает на каждое нажатие
typedef void (*button_task_callback_t)(void);

// привязывает колбэк к конкретной кнопке
void button_task_init(platform_button_t button, button_task_callback_t on_press,
                      button_task_callback_t on_long_press);
void button_task_handle(void);
bool button_task_is_pressed(platform_button_t button);
uint32_t button_task_get_press_count(platform_button_t button);
