#!/usr/bin/env python3
"""Put a Cambot on Wi-Fi over its USB cable, using Improv serial.

    python firmware/tools/improv_wifi.py            # pick a network, then type its password
    python firmware/tools/improv_wifi.py --ssid NAME  # no menu, for scripts and agents
    python firmware/tools/improv_wifi.py --info     # show the camera's state and link only

The Wi-Fi password is read at a hidden prompt (or from CAMBOT_WIFI_PASSWORD)
and is never printed. On success the camera prints a one-time link to its
setup page, where you choose the camera password. The link works once and
expires after 30 minutes. Needs pyserial.
"""
import argparse, getpass, glob, os, sys, time

try:
    import serial
except ImportError:
    sys.exit('pyserial is missing: pip install pyserial')

HDR = b'IMPROV'
STATES = {2: 'ready (no Wi-Fi saved)', 3: 'connecting', 4: 'on Wi-Fi'}
ERRORS = {1: 'invalid request', 2: 'unknown request', 3: 'could not join that network (check the password)', 0xff: 'unknown error'}


def packet(ptype, data):
    body = HDR + bytes([1, ptype, len(data)]) + bytes(data)
    return body + bytes([sum(body) & 0xff])


def rpc(cmd, payload=b''):
    return packet(3, bytes([cmd, len(payload)]) + payload)


def strings(data):
    total, i, out = data[1], 2, []
    while i < 2 + total:
        n = data[i]
        out.append(data[i + 1:i + 1 + n].decode(errors='replace'))
        i += 1 + n
    return out


class Camera:
    def __init__(self, path):
        s = serial.Serial()
        s.port, s.baudrate, s.timeout = path, 115200, 0.1
        s.dtr = s.rts = False  # opening the port must not reset the camera
        s.open()
        self.s, self.buf = s, b''

    def send(self, data):
        self.s.write(data)

    def packets(self, secs, stop):
        """Read packets for up to secs seconds; return early once stop(packets) is true."""
        end, got = time.time() + secs, []
        while time.time() < end:
            self.buf += self.s.read(512)
            while True:
                i = self.buf.find(HDR)
                if i < 0:
                    self.buf = self.buf[-5:]
                    break
                self.buf = self.buf[i:]
                if len(self.buf) < 9 or len(self.buf) < 10 + self.buf[8]:
                    break
                n = self.buf[8]
                p, self.buf = self.buf[:10 + n], self.buf[10 + n:]
                if p[6] == 1 and (sum(p[:-1]) & 0xff) == p[-1]:
                    got.append((p[7], p[9:9 + n]))
            if stop(got):
                return got
        return got


def find_port(arg):
    if arg:
        return arg
    ports = sorted(glob.glob('/dev/cu.usbserial*') + glob.glob('/dev/cu.usbmodem*') + glob.glob('/dev/ttyUSB*') + glob.glob('/dev/ttyACM*'))
    if not ports:
        sys.exit('No camera found. Plug in the USB cable, or pass --port.')
    if len(ports) > 1:
        print('Several serial ports; using', ports[0], '(pass --port to choose)')
    return ports[0]


def show_state(cam):
    cam.send(rpc(2))
    got = cam.packets(5, lambda g: any(t == 1 for t, _ in g) and (g[-1][0] == 4 or any(t == 1 and d[0] != 4 for t, d in g)))
    for t, d in got:
        if t == 1:
            print('Camera state:', STATES.get(d[0], hex(d[0])))
        elif t == 4 and strings(d):
            print('Setup link:', strings(d)[0])
    return got


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--port', help='serial port (default: the first USB serial port)')
    ap.add_argument('--ssid', help='join this network without showing the menu')
    ap.add_argument('--info', action='store_true', help='show the camera and its state, then stop')
    args = ap.parse_args()

    port = find_port(args.port)
    cam = Camera(port)
    print('Talking to the camera on', port)

    cam.send(rpc(3))
    info = [strings(d) for t, d in cam.packets(5, lambda g: any(t == 4 for t, _ in g)) if t == 4]
    if not info:
        sys.exit('The camera did not answer. Wait 10 seconds after it powers on, then try again.')
    name, version, chip, device = (info[0] + ['?'] * 4)[:4]
    print(f'Found {name} {version} ({chip}), id {device}')
    if args.info:
        show_state(cam)
        return

    ssid = args.ssid
    if not ssid:
        print('Scanning for Wi-Fi networks...')
        cam.send(rpc(4))
        nets = []
        for t, d in cam.packets(15, lambda g: any(t == 4 and d[1] == 0 for t, d in g)):
            if t == 4 and d[1]:
                ssid, rssi, secured = strings(d)
                nets.append((ssid, int(rssi), secured == 'YES'))
        if nets:
            for i, (ssid, rssi, secured) in enumerate(nets, 1):
                print(f'  {i:2}. {ssid:32} {rssi:4} dBm{"" if secured else "  (open)"}')
        else:
            print('  No networks found.')
        choice = input('Network number, or type a name: ').strip()
        ssid = nets[int(choice) - 1][0] if choice.isdigit() and 0 < int(choice) <= len(nets) else choice
        if not ssid:
            sys.exit('No network chosen.')

    password = os.environ.get('CAMBOT_WIFI_PASSWORD')
    if password is None:
        password = getpass.getpass(f'Password for {ssid} (hidden): ')
    s, p = ssid.encode(), password.encode()
    if len(s) > 32 or len(p) > 64:
        sys.exit('The network name or password is too long.')

    print(f'Asking the camera to join {ssid}. This takes up to 30 seconds...')
    cam.send(rpc(1, bytes([len(s)]) + s + bytes([len(p)]) + p))
    done = lambda g: any(t == 4 for t, _ in g) or any(t == 2 and d[0] != 0 for t, d in g)
    got = cam.packets(45, done)
    for t, d in got:
        if t == 2 and d[0]:
            sys.exit('Failed: ' + ERRORS.get(d[0], hex(d[0])) + '. The camera kept its previous settings.')
        if t == 4:
            links = strings(d)
            print('Joined. The camera saved the network.')
            if links:
                print('\nOpen this link to choose the camera password (works once, for 30 minutes):')
                print('  ' + links[0])
            return
    sys.exit('No answer from the camera within 45 seconds. Run with --info to see its state.')


if __name__ == '__main__':
    main()
