import serial, time, re

PORT = "/dev/ttyACM0"

def text_lines(b):
    return " | ".join(m.decode() for m in re.findall(rb"[ -~]{4,}", b))

def sync_positions(data):
    return [i for i in range(len(data) - 1)
            if (data[i], data[i + 1]) in ((0x5A, 0xA5), (0xA5, 0x5A))]

with serial.Serial(PORT, timeout=0.3) as ser:
    ser.reset_input_buffer()
    ser.write(b"stream_stop\n"); time.sleep(0.3)
    print("stream_stop:", text_lines(ser.read(1 << 16)) or "<ответ не найден>")

    ser.write(b"stream_start 8\n")
    buf, t0 = b"", time.time()
    while time.time() - t0 < 1.0:
        buf += ser.read(1 << 16)
    print("stream_start 8:", text_lines(buf) or "<ответ не найден>")

    time.sleep(0.2)
    data = ser.read(1 << 17)
    print("прочитано байт:", len(data))
    pos = sync_positions(data)
    print("синхрослов:", len(pos), "первые:", pos[:8])
    if len(pos) > 1:
        print("расстояния между кадрами:", [b - a for a, b in zip(pos, pos[1:])][:8])
        print("начало кадра:", data[pos[0]:pos[0] + 32].hex(" "))

    ser.write(b"stream_stop\n")
    time.sleep(0.5)
    print("stream_stop:", text_lines(ser.read(1 << 20)) or "<ответ не найден>")