"""Local USB HID bridge for an explicitly authorized Screeen control session.

Input: newline-delimited JSON on stdin from a trusted local process only.
No network listener. The RP2040 firmware independently releases held inputs
when frames stop arriving for 250 ms.
"""
import argparse
import json
import sys
import threading
import time


def frame(kind, payload=b''):
    lengths = {1: 4, 2: 7, 3: 0}
    if kind not in lengths or len(payload) != lengths[kind]:
        raise ValueError('invalid HID frame')
    checksum = kind ^ len(payload)
    for value in payload:
        checksum ^= value
    return bytes([0xA5, kind, len(payload)]) + payload + bytes([checksum])


def encode(obj):
    typ = obj['type']
    if typ == 'release':
        return frame(3)
    if typ == 'mouse':
        dx, dy, wheel, buttons = (int(obj.get(k, 0)) for k in ('dx', 'dy', 'wheel', 'buttons'))
        if not (-127 <= dx <= 127 and -127 <= dy <= 127 and -127 <= wheel <= 127 and 0 <= buttons <= 31):
            raise ValueError('mouse value out of range')
        return frame(1, bytes([dx & 255, dy & 255, wheel & 255, buttons]))
    if typ == 'keyboard':
        modifier = int(obj.get('modifier', 0))
        keys = [int(x) for x in obj.get('keys', [])]
        if not 0 <= modifier <= 255 or len(keys) > 6 or any(x < 0 or x > 255 for x in keys):
            raise ValueError('invalid keyboard state')
        return frame(2, bytes([modifier] + keys + [0] * (6 - len(keys))))
    raise ValueError('unsupported event')


class Bridge:
    def __init__(self, port):
        self.port = port
        self.lock = threading.Lock()
        self.last_input = time.monotonic()
        self.enabled = False
        self._clear()

    def _clear(self):
        self.mouse_buttons = 0
        self.keyboard = {'type': 'keyboard', 'modifier': 0, 'keys': []}

    def _write(self, packet):
        try:
            written = self.port.write(packet)
            if written is not None and written != len(packet):
                raise OSError('incomplete serial write')
        except Exception:
            self.enabled = False
            self._clear()
            raise

    def _deactivate(self):
        self.enabled = False
        self._clear()
        self._write(frame(3))

    def _active(self):
        # Called inside the same lock as the write, also on the input thread.
        if self.enabled and time.monotonic() - self.last_input > 1.0:
            self._deactivate()
        return self.enabled

    def activate(self):
        with self.lock:
            if self._active():
                return
            self.enabled = True
            self.last_input = time.monotonic()

    def deactivate(self):
        with self.lock:
            self._deactivate()

    def send(self, event):
        with self.lock:
            if not self._active():
                return
            packet = encode(event)
            self._write(packet)
            if event['type'] == 'release':
                self._clear()
            elif event['type'] == 'mouse':
                self.mouse_buttons = int(event.get('buttons', 0))
            elif event['type'] == 'keyboard':
                self.keyboard = {'type': 'keyboard', 'modifier': packet[3], 'keys': list(packet[4:10])}
            self.last_input = time.monotonic()

    def refresh(self):
        # Refresh held-state at 20 Hz. Do not refresh stale sessions forever.
        with self.lock:
            if not self._active():
                return
            if self.mouse_buttons:
                self._write(encode({'type': 'mouse', 'buttons': self.mouse_buttons}))
            self._write(encode(self.keyboard))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--port', required=True, help='Local RP2040 CDC port, e.g. COM5')
    args = parser.parse_args()
    try:
        import serial
    except ImportError as exc:
        raise SystemExit('Install pyserial: python -m pip install pyserial') from exc
    with serial.Serial(args.port, 115200, timeout=0.1, write_timeout=0.2) as port:
        bridge = Bridge(port)
        stop = threading.Event()
        def refresher():
            while not stop.wait(0.05):
                try:
                    bridge.refresh()
                except Exception:
                    stop.set()
                    return
        thread = threading.Thread(target=refresher, daemon=True)
        thread.start()
        try:
            for line in sys.stdin:
                try:
                    obj = json.loads(line)
                    if obj.get('type') == 'enable':
                        # Local explicit activation; network authorization must be enforced upstream.
                        bridge.activate()
                    elif obj.get('type') == 'disable':
                        bridge.deactivate()
                    else:
                        bridge.send(obj)
                except (ValueError, KeyError, TypeError) as exc:
                    print(f'ignored invalid input: {exc}', file=sys.stderr)
        finally:
            stop.set()
            thread.join(timeout=0.2)
            bridge.deactivate()


if __name__ == '__main__':
    main()
