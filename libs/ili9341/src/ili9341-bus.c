#include "ili9341/ili9341-bus.h"

void ili9341_bus_end(const ili9341_bus_t *bus){
    bus->cs->set(bus->cs->context, true);
}

bool ili9341_bus_write_data(const ili9341_bus_t *bus, const uint8_t *data, size_t size){
    return bus->spi->write(bus->spi->context, data, size) == size;
}

static bool begin_command(const ili9341_bus_t *bus, uint8_t command){
    bus->cs->set(bus->cs->context, false); // опускаем CS при старте
    bus->dc->set(bus->dc->context, false);  // отправляем команду поэтому D/C тоже опускаем
    if (ili9341_bus_write_data(bus, &command, 1))
        return true;

    ili9341_bus_end(bus);
    return false;
}

bool ili9341_bus_begin_write(const ili9341_bus_t *bus, uint8_t command){
    if (!begin_command(bus, command))
        return false;

    bus->dc->set(bus->dc->context, true);
    return true;
}

bool ili9341_bus_write_command(const ili9341_bus_t *bus, uint8_t command, const uint8_t *data, size_t size){
    if (data == NULL || size == 0){
        /* короткая запись: begin_command оставил CS низким -> поднимаем */
        if (!begin_command(bus, command)){
            return false;
        }

        ili9341_bus_end(bus);
        return true;
    }

    if (!ili9341_bus_begin_write(bus, command)){
        return false;
    }

    if (!ili9341_bus_write_data(bus, data, size)){
        ili9341_bus_end(bus);
        return false;
    }

    ili9341_bus_end(bus);
    return true;
}

bool ili9341_bus_read_command(const ili9341_bus_t *bus, uint8_t command, uint8_t *buffer, size_t length){
    if (!begin_command(bus, command))
        return false;

    /* после успешной команды идут читаемые данные:
       CS остаётся низким между командой и чтением */
    bus->dc->set(bus->dc->context, true);   // D/C поднять так как читаем данные
    size_t read = bus->spi->read(bus->spi->context, buffer, length);    // считываем данные
    ili9341_bus_end(bus);   // CS поднять по окончании чтения

    return read == length; //возврат результата сравнения числа прочитанных байтов с запрошенным
}