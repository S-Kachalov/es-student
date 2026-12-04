#include "bme280-driver.h"
#include "bme280-regs.h"
#include <stdbool.h>

// Ожидание готовности в `bme280-driver.c`
enum { RESET_STARTUP_US = 2000, READY_TIMEOUT_US = 20000 };

static bme280_status_t check_id(bme280_t *sensor) {
  uint8_t id;
  if (!sensor->read(sensor->interface, 0xD0, &id, 1)) {
    return BME280_IO_ERROR;
  }

  return id == 0x60 ? BME280_OK : BME280_WRONG_DEVICE;
}

// Запись одного байта
static bool write_byte(bme280_t *sensor, uint8_t reg, uint8_t value) {
  return sensor->write(sensor->interface, reg, &value, 1);
}

static bme280_status_t wait_ready(bme280_t *sensor, bool resetting) {
  uint64_t start = sensor->time_us(sensor->interface);
  if (resetting) {
    while (sensor->time_us(sensor->interface) - start < RESET_STARTUP_US) {
    }
  }

  while (sensor->time_us(sensor->interface) - start < READY_TIMEOUT_US) {
    uint8_t regs[2] = {0};
    if (!sensor->read(sensor->interface, REG_STATUS, regs, resetting ? 1 : 2)) {
      return BME280_IO_ERROR;
    }

    if (sensor->time_us(sensor->interface) - start >= READY_TIMEOUT_US) {
      break;
    }

    if (resetting ? !(regs[0] & STATUS_IM_UPDATE)
                  : !(regs[0] & STATUS_MEASURING) && !(regs[1] & MODE_MASK)) {
      return BME280_OK;
    }
  }

  if (sensor->log != NULL) {
    sensor->log(sensor->interface, resetting
                                       ? "Истекло время ожидания после сброса"
                                       : "Истекло время ожидания измерения");
  }

  return BME280_TIMEOUT;
}

static uint32_t read_adc20(const uint8_t *bytes) {
  return (uint32_t)bytes[0] << 12 | (uint32_t)bytes[1] << 4 | bytes[2] >> 4;
}

//------------------------------------------------------------------------------
bme280_status_t bme280_check_id(bme280_t *sensor) {
  if (sensor == NULL) {
    return BME280_BAD_ARGUMENT;
  }
  if (!sensor->_init) {
    return BME280_NOT_INITIALIZED;
  }
  if (sensor->read == NULL) {
    return BME280_BAD_ARGUMENT;
  }

  return check_id(sensor);
}

bme280_status_t bme280_init(bme280_t *sensor) {
  // сохранить проверки и диагностику из п4.2.1, теперь обязательны ещё write и
  // time_us

  // если sensor равен NULL, вернуть BME280_BAD_ARGUMENT
  if (sensor == NULL) {
    return BME280_BAD_ARGUMENT;
  }

  // если read, write и time_us не заданы, вернуть BME280_BAD_ARGUMENT
  if (sensor->read == NULL || sensor->write == NULL ||
      sensor->time_us == NULL) {
    return BME280_BAD_ARGUMENT;
  }

  // при ошибке проверки ID сразу вернуть её статус
  bme280_status_t status = check_id(sensor);
  if (status != BME280_OK) {
    return status;
  }

  // при успешной проверке ID продолжить с обоими признаками сброшенными
  sensor->_init = false;
  sensor->ready = false;

  // записать SOFT_RESET в REG_RESET через write_byte()
  write_byte(sensor, REG_RESET, SOFT_RESET);

  // дождаться готовности через wait_ready(sensor, true), при ошибке вернуть её
  // статус
  status = wait_ready(sensor, true);
  if (status != BME280_OK) {
    return status;
  }

  // записать 0x00 в REG_CONFIG, OSRS_X1 в REG_CTRL_HUM и CTRL_MEAS_X1 в
  // REG_CTRL_MEAS при любом неудачном обмене вернуть BME280_IO_ERROR
  if (!write_byte(sensor, REG_CONFIG, 0x00)) {
    return BME280_IO_ERROR;
  }
  if (!write_byte(sensor, REG_CTRL_HUM, OSRS_X1)) {
    return BME280_IO_ERROR;
  }
  if (!write_byte(sensor, REG_CTRL_MEAS, CTRL_MEAS_X1)) {
    return BME280_IO_ERROR;
  }
  sensor->_init = true;
  sensor->ready = true;
  return BME280_OK;
}

bme280_status_t bme280_read_reg(bme280_t *sensor, uint8_t reg, uint8_t *buffer,
                                size_t length) {
  // проверить sensor и _init, как в bme280_check_id()
  if (sensor == NULL) {
    return BME280_BAD_ARGUMENT;
  }
  if (!sensor->_init) {
    return BME280_NOT_INITIALIZED;
  }
  // проверить read, buffer и условие 1 <= length <= 0x100 - reg
  if (sensor->read == NULL || buffer == NULL) {
    return BME280_BAD_ARGUMENT;
  }
  if (!(length >= 1 && length <= (0x100 - reg))) {
    return BME280_BAD_ARGUMENT;
  }

  // вернуть BME280_OK после полного чтения, иначе BME280_IO_ERROR
  if (!sensor->read(sensor->interface, reg, buffer, length)) {
    return BME280_IO_ERROR;
  }
  return BME280_OK;
}

bme280_status_t bme280_write_reg(bme280_t *sensor, uint8_t reg, uint8_t value) {
  // проверить sensor и _init
  if (sensor == NULL) {
    return BME280_BAD_ARGUMENT;
  }
  if (!sensor->_init) {
    return BME280_NOT_INITIALIZED;
  }
  // если write не задана, вернуть BME280_BAD_ARGUMENT
  if (sensor->write == NULL) {
    return BME280_BAD_ARGUMENT;
  }

  // сбросить ready перед попыткой записи
  sensor->ready = false;

  // вернуть BME280_OK после write_byte(), иначе BME280_IO_ERROR
  if (!write_byte(sensor, reg, value)) {
    return BME280_IO_ERROR;
  }
  return BME280_OK;
}

bme280_status_t bme280_measure_raw(bme280_t *sensor, bme280_raw_t *out) {
  // проверить sensor и _init
  if (sensor == NULL) {
    return BME280_BAD_ARGUMENT;
  }
  if (!sensor->_init) {
    return BME280_NOT_INITIALIZED;
  }

  // проверить out, ready, read, write и time_us
  if (sensor->read == NULL || sensor->write == NULL ||
      sensor->time_us == NULL) {
    return BME280_BAD_ARGUMENT;
  }

  if (out == NULL || !sensor->ready) {
    return BME280_BAD_ARGUMENT;
  }
  sensor->ready = false;

  // записать CTRL_MEAS_X1 | MODE_FORCED в REG_CTRL_MEAS
  write_byte(sensor, REG_CTRL_MEAS, (CTRL_MEAS_X1 | MODE_FORCED));

  // дождаться окончания через wait_ready(sensor, false), при ошибке вернуть её
  // статус
  bme280_status_t status = wait_ready(sensor, false);
  if (status != BME280_OK) {
    return status;
  }

  uint8_t buffer[8];
  // прочитать с REG_DATA в buffer одним вызовом read, передав sensor->interface
  // при сбое чтения вернуть BME280_IO_ERROR
  if (!sensor->read(sensor->interface, REG_DATA, buffer, 8)) {
    return BME280_IO_ERROR;
  }

  *out = (bme280_raw_t){
      .pressure = read_adc20(buffer),
      .temperature = read_adc20(buffer + 3),
      .humidity = (uint16_t)((uint16_t)buffer[6] << 8 | buffer[7]),
  };
  sensor->ready = true;
  return BME280_OK;
}

bme280_status_t bme280_measure(bme280_t *sensor, bme280_sample_t *out) {
  // проверить sensor и _init
  return BME280_UNIMPLEMENTED;
}
