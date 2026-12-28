#!/usr/bin/env python3
"""Pretend to be a K4 running K4-IQ, for development without the radio.

Serves the K4-IQ stream (TLS + SCRAM-SHA-256-PLUS) and a small subset of CAT.
Standard library only; needs the openssl command for a throwaway certificate.

    python3 tools/k4sim.py            # IQ on 10484, CAT on 9200, password "test"
"""
import argparse, base64, hashlib, hmac, math, os, random, re, select, socket, ssl, struct
import subprocess, sys, tempfile, threading, time
from array import array

ALPN = 'k4iq-scram-1'
GS2 = b'p=tls-server-end-point,,'
ROUNDS = 600000
HEADER = struct.Struct('<4sBBHIQQQII')
BLOCK = 4096
# (offset from center in Hz, amplitude, keyed). Deliberately lopsided so a
# mirrored spectrum is obvious.
SIGNALS = (((20000, .1, False), (-35000, .01, False), (8000, .003, True), (-12500, .002, True)),
           ((-30000, .05, False), (11000, .004, True)))


class Radio:
    def __init__(self):
        self.lock = threading.RLock()
        self.v = {'FA': 14074000, 'FB': 14030000, 'FI': 14080000, 'FI$': 14040000, 'MD': 2, 'MD$': 3,
                  'BW': 270, 'BW$': 50, 'IS': 150, 'IS$': 60, 'CW': 60, 'SB': 1, '#DPM': 2, 'VT': 12, 'VT$': 13, 'TQ': 0,
                  'RT': 0, 'RT$': 0, 'RO': 0, 'RO$': 0, 'FT': 0, 'XT': 0, 'TS': 0, 'KS': 25}
        # As text: the last digit of PA and RA is whether it is on
        self.front = {'PA': '10', 'PA$': '10', 'RA': '060', 'RA$': '060', 'GT': '1', 'GT$': '2', 'AN': '1', 'AR': '2', 'AR$': '4', 'PC': '050H',
                      'ACN1': 'BEAM', 'ACN2': 'ANT2', 'ACN3': 'ANT3', 'ACN4': 'RX1', 'ACN5': 'RX2', 'OM': ' AP-S---4----'}
        self.sending = 0                # transmits a message until then
        self.sent = []
        self.filters = {}               # (vfo, mode): (BW, IS), as the K4 keeps them

    follow = False                      # the span goes where the VFO goes

    def message(self, cmd):
        """Starts and stops messages as the K4 does. Voice message 8 is empty. LOG shows them; nothing is transmitted."""
        stop = cmd in ('KY @', 'PB0', 'RX', 'DA0')
        with self.lock:
            on_air = self.v['MD$' if self.v['FT'] else 'MD']
            if stop:
                self.sending = min(self.sending, time.monotonic())
            elif cmd.startswith('KY ') and on_air in (3, 7) and len(cmd) <= 63:
                # A word, PARIS, is 5 characters and a space long
                self.sending = max(time.monotonic(), self.sending) + (len(cmd) - 3) * 10 / self.v['KS']
            elif re.fullmatch('PB[1-7]', cmd) and on_air in (1, 2, 4, 5):
                self.sending = time.monotonic() + 4
            else:
                return
        self.sent.append(cmd)

    def answer(self, cmd):
        if cmd == 'LOG':                # for tests; not a command of the K4
            return 'LOG' + '|'.join(self.sent) + ';'
        if cmd[:3] == 'KY ' or cmd in ('RX', 'DA0') or re.fullmatch('PB[0-8]', cmd):
            self.message(cmd)
            return ''
        if cmd == 'TQ':
            return f"TQ{int(bool(self.v['TQ']) or time.monotonic() < self.sending)};"
        if cmd == 'PCX' or cmd in self.front:
            name = 'PC' if cmd == 'PCX' else cmd
            return f'{name}{self.front[name]};'
        m = re.fullmatch(r'(PA\$?)([0-3][01])|(RA\$?)((?:00|03|06|09|12|15|18|21)[01])|(GT\$?)([0-2])|(AN)([1-3])|(AR\$?)([0-7])|(PC)(\d{3}[LH])', cmd)
        if m:
            name, value = [g for g in m.groups() if g is not None]
            if name != 'PC' or 1 <= int(value[:3]) <= (110 if value[3] == 'H' else 100):
                self.front[name] = value
            return ''
        if cmd == 'KY':
            return 'KY0;'
        if cmd == 'KS':
            return f"KS{self.v['KS']:03d};"
        m = re.fullmatch(r'(#?[A-Z]+\$?)([+-]?\d*)', cmd)
        if not m:
            return cmd + '?;'
        name, arg = m.groups()
        if name in ('SMH', 'SMH$'):
            return f'{name}{-73 + random.randint(-3, 3):+04d};'
        if name == 'AB' and arg in ('3', '5'):
            with self.lock:
                for a, b in (('FA', 'FB'), ('MD', 'MD$'), ('BW', 'BW$'), ('IS', 'IS$')):
                    self.v[a], self.v[b] = self.v[b] if arg == '5' else self.v[a], self.v[a]
            return ''
        if name not in self.v:
            return cmd + '?;'
        with self.lock:
            if arg:
                value, vfo = int(arg), '$' if name.endswith('$') else ''
                mode = self.v['MD' + vfo]
                default = {1: (270, 150), 2: (270, 150), 3: (50, 60), 7: (50, 60), 4: (1200, 150), 5: (600, 150)}
                if name == 'MD' + vfo and value != mode:
                    self.filters[vfo, mode] = self.v['BW' + vfo], self.v['IS' + vfo]
                    self.v['BW' + vfo], self.v['IS' + vfo] = self.filters.get((vfo, value), default.get(value, (300, 150)))
                if name == 'IS' + vfo and value >= 9000:
                    value = default.get(mode, (300, 150))[1]
                if name == 'BW' + vfo and not 5 <= value <= 1500:
                    return f"{name}{self.v[name]:04d};"
                self.v[name] = value
                if self.follow and name in ('FA', 'FB'):
                    self.v['FI' if name == 'FA' else 'FI$'] = value + 5000
                return ''
            if name in ('RO', 'RO$'):
                return f'{name}{self.v[name]:+05d};'
            width = {'FA': 11, 'FB': 11, 'FI': 11, 'BW': 4, 'IS': 4, 'CW': 2, 'VT': 2}.get(name.rstrip('$'), 1)
            return f'{name}{self.v[name]:0{width}d};'


MORSE = dict(zip('ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789', (
    '.- -... -.-. -.. . ..-. --. .... .. .--- -.- .-.. -- -. --- .--. --.- .-. ... - ..- ...- .-- -..- -.-- --.. '
    '----- .---- ..--- ...-- ....- ..... -.... --... ---.. ----.').split()))
# offset from center, amplitude, words per minute, text (two real calls, the rest made up)
CW = (((-19000, .004, 25, 'CQ CQ DE AA5SH AA5SH K'), (-15500, .0004, 20, 'CQ DE DL1ABC DL1ABC K'),
       (-15250, .002, 28, 'W1XYZ DE G4XYZ UR 5NN 5NN TU'), (-9000, .001, 32, 'CQ TEST W1AW W1AW'),
       (4000, .0003, 18, 'CQ CQ DE JA7XYZ JA7XYZ K'), (9000, .02, 30, 'CQ TEST VE9XYZ VE9XYZ'),
       (13000, .0002, 22, 'CQ DE OK2XYZ OK2XYZ K')),
      ((-6000, .001, 24, 'CQ CQ DE F5XYZ F5XYZ K'),))


def make_cw(channel, rate):
    """24 looping seconds of Morse stations."""
    seconds, rng = 24, random.Random(channel)
    n = rate * seconds
    out = array('d', bytes(16 * n))
    for i in range(2 * n):
        out[i] = rng.gauss(0, 2e-4)
    for hz, amp, wpm, text in CW[channel]:
        unit, t = 1.2 / wpm, .5
        turn = complex(math.cos(2 * math.pi * hz / rate), math.sin(2 * math.pi * hz / rate))
        while t + 14 * len(text) * unit < seconds:
            for c in text + ' ':
                for mark in MORSE.get(c, ''):
                    length = unit * (3 if mark == '-' else 1)
                    a, b, edge = int(t * rate), int((t + length) * rate), rate // 200
                    z = amp * complex(math.cos(2 * math.pi * hz * a / rate), math.sin(2 * math.pi * hz * a / rate))
                    for i in range(a, b):
                        e = min(1, (i - a) / edge, (b - i) / edge)
                        e = e * e * (3 - 2 * e)
                        out[2 * i] += z.real * e
                        out[2 * i + 1] += z.imag * e
                        z *= turn
                    t += length + unit
                t += unit * (2 if c != ' ' else 4)
            t += 1
    return out


# FT8: Hz above the dial frequency, amplitude, tones. In order:
# CQ AA5SH EM10, CQ W1AW FN31, K1ABC JA7XYZ -12, CQ POTA N5CS EM13, DL1ABC G4XYZ R-07, CQ VE9XYZ FN65
FT8 = ((600, 0.002, '3140652000000001061111312405044532463140652754626617437434710577532125313140652'),
       (850, 0.0006, '3140652000000001006774623106034423003140652734564663621004325777226765323140652'),
       (1200, 0.0003, '3140652032247523607556257417461432613140652160475613210650066374101457723140652'),
       (1500, 0.004, '3140652000577647506151673605047320733140652720167044247412133035124700523140652'),
       (1900, 0.001, '3140652231056031505530366127462025573140652122321535064720432374260251213140652'),
       (2400, 0.0004, '3140652000000001140504652506027322653140652745123756425145636004117543453140652'))
FT8_DIAL, DIGITAL_CENTER = 14074000, 14080000
BAUDOT = 'E\nA SIU\rDRJNFCKTZLWHYPQOBG\0MXV'         # letters, from code 1
FIGURES = {'5': 16, '9': 24, '0': 22, '1': 23, '2': 19, '3': 1}
# Mark frequency from center, amplitude, text
RTTY = ((9085, .002, 'CQ TEST AA5SH AA5SH CQ  '), (15085, .0005, 'W1AW DE F5XYZ F5XYZ 599 599 K  '))


def rtty_bits(text):
    """(mark, length in bits), start and stop bits included."""
    figures, codes = False, []
    for c in text:
        if (c in FIGURES) != figures and c != ' ':
            figures = c in FIGURES
            codes.append(27 if figures else 31)
        codes.append(FIGURES[c] if c in FIGURES else BAUDOT.index(c) + 1)
        figures = figures and c != ' '
    for code in codes:
        yield 0, 1
        for i in range(5):
            yield code >> i & 1, 1
        yield 1, 1.5


# The middle from center, amplitude, text
PSK31 = ((-9100, .001, 'CQ CQ de AA5SH AA5SH k '), (-8400, .0003, 'W1AW de G4XYZ G4XYZ tnx fer call '))
VARICODE = dict(zip(' ACGHQSWXYZ145acdefhklnrtx', (
    '1 1111101 10101101 11111101 101010101 111011101 1101111 101011101 101110101 101111011 1010101101 10111101 101110111 '
    '101011011 1011 101111 101101 11 111101 101011 10111111 11011 1111 10101 101 11011111').split()))


def make_digital(channel, rate):
    """One FT8 period, to be played from its start. MAIN only; SUB has noise."""
    rng = random.Random(channel)
    n = rate * 15
    out = array('d', bytes(16 * n))
    for i in range(2 * n):
        out[i] = rng.gauss(0, 2e-4)

    def fsk(at, amp, pieces):
        z = complex(amp, 0)
        for hz, seconds in pieces:
            turn = complex(math.cos(2 * math.pi * hz / rate), math.sin(2 * math.pi * hz / rate))
            end = at + seconds * rate
            for i in range(math.ceil(at), min(n, math.ceil(end))):
                out[2 * i] += z.real
                out[2 * i + 1] += z.imag
                z *= turn
            at = end

    if channel == 0:
        base = FT8_DIAL - DIGITAL_CENTER
        for hz, amp, tones in FT8:
            fsk(.5 * rate, amp, [(base + hz + 6.25 * int(t), .16) for t in tones])
        for hz, amp, text in RTTY:
            fsk(0, amp, [(hz - (0 if mark else 170), length / 45.45) for mark, length in list(rtty_bits(text)) * 12])
        for hz, amp, text in PSK31:
            bits = '0' * 12 + ''.join(VARICODE[c] + '00' for c in text) * 20
            length, sign, i = rate / 31.25, amp, 0
            z, turn = 1 + 0j, complex(math.cos(2 * math.pi * hz / rate), math.sin(2 * math.pi * hz / rate))
            for b, bit in enumerate(bits):
                while i < min(n, (b + 1) * length):
                    v = z * (sign if bit == '1' else sign * math.cos(math.pi * (i / length - b)))
                    out[2 * i] += v.real
                    out[2 * i + 1] += v.imag
                    z *= turn
                    i += 1
                sign = sign if bit == '1' else -sign
    return out


def make_signal(channel, rate, pulses=False):
    """One second of samples; whole-Hz tones make it loop seamlessly."""
    rng = random.Random(channel)
    re_, im_ = ([rng.gauss(0, 2e-4) for _ in range(rate)] for _ in range(2))
    dots = rate // 16
    for hz, amp, keyed in SIGNALS[channel]:
        rot = complex(math.cos(2 * math.pi * hz / rate), math.sin(2 * math.pi * hz / rate))
        z = complex(amp, 0)
        for k in range(rate):
            if not keyed or k // dots % 4 != 3:
                re_[k] += z.real
                im_[k] += z.imag
            z *= rot
    if pulses:                          # power-line noise, 120 bursts a second
        for start in range(0, rate, rate // 120):
            for k in range(start, min(start + rate // 25000, rate)):
                re_[k] += rng.gauss(0, .3)
                im_[k] += rng.gauss(0, .3)
    out = array('d', bytes(16 * rate))
    out[::2] = array('d', re_)
    out[1::2] = array('d', im_)
    return out


# Every third NCDXF beacon is not heard; the others at these amplitudes for 100 W.
BEACONS = '4U1UN VE8AT W6WX KH6RS ZL6B VK6RBP JA2IGY RR9O VR2B 4S7B ZS6DN 5Z4B 4X6TU OH2B CS3B LU4AA OA4B YV5B'.split()
BEACON_HZ = (14100000, 18110000, 21150000, 24930000, 28200000)
BEACON_AMP = (1e-3, 1.5e-4, 0)


def beacon_marks(n):
    """(from, to, amplitude) of one turn, in seconds."""
    unit, t, amp = 1.2 / 22, .05, BEACON_AMP[n % 3]
    for c in BEACONS[n]:
        for mark in MORSE[c]:
            length = unit * (3 if mark == '-' else 1)
            yield t, t + length, amp
            t += length + unit
        t += 2 * unit
    for k in range(4):
        yield t, t + 1, amp * 10 ** (-k / 2)
        t += 1.1


def beacon_block(noise, first, center, rate):
    """One block from sample `first`, counted from the epoch."""
    at = first % (len(noise) // 2 - BLOCK)
    out = noise[2 * at:2 * (at + BLOCK)]
    for band, hz in enumerate(BEACON_HZ):
        if abs(hz - center) > .45 * rate:
            continue
        turn, i = divmod(first, 10 * rate)
        w = 2 * math.pi * (hz - center) / rate
        rot = complex(math.cos(w), math.sin(w))
        for a, b, amp in beacon_marks((turn - band) % 18):
            a, b = max(0, int(a * rate) - i), min(BLOCK, int(b * rate) - i)
            if amp and a < b:
                p = w * ((first + a) % rate)            # whole Hz, so it repeats each second
                z = amp * complex(math.cos(p), math.sin(p))
                for k in range(a, b):
                    out[2 * k] += z.real
                    out[2 * k + 1] += z.imag
                    z *= rot
    return out


def encode(samples, bits):
    width = bits // 8
    scale = 32768 if width == 2 else 1048576
    if width == 3:
        return b''.join(int(max(-7.9, min(7.9, v)) * scale).to_bytes(3, 'little', signed=True) for v in samples)
    a = array('h' if width == 2 else 'i', (int(max(-.999, min(.999, v)) * scale) for v in samples))
    if sys.byteorder == 'big':
        a.byteswap()
    return a.tobytes()


def mac(key, msg):
    return hmac.digest(key, msg, 'sha256')


class Server:
    def __init__(self, args):
        self.args = args
        self.radio = Radio()
        self.busy = threading.Lock()
        width = 2 * args.bits // 8
        self.data = [encode(make_cw(c, args.rate) if args.cw else make_digital(c, args.rate) if args.digital
                            else make_signal(c, args.rate, args.pulses), args.bits)
                     for c in range(args.receivers)]
        if args.diversity:              # the same on SUB, which began a little earlier
            late = 37 * width
            self.data = [self.data[0], self.data[0][-late:] + self.data[0][:-late]]
            self.radio.v.update({'FB': 14074000, 'FI$': 14080000, 'MD$': 2, 'BW$': 270, 'IS$': 150})
        if args.cw:
            self.radio.v.update({'FA': 14031000, 'FB': 14028000, 'FI': 14035000, 'FI$': 14035000, 'MD': 3, 'BW': 50, 'IS': 60})
        if args.beacons:
            self.radio.follow = True
            self.radio.v.update({'FI': 14079000, 'FI$': 14035000})
            self.noise = [array('d', (random.gauss(0, 2e-4) for _ in range(6 * args.rate))) for _ in range(args.receivers)]
        if args.digital:
            self.radio.v.update({'FA': 14074000, 'FB': 14089085, 'FI': DIGITAL_CENTER, 'FI$': DIGITAL_CENTER, 'MD': 6, 'MD$': 6})
        self.block = BLOCK * width
        # A block may run past the end of the loop.
        self.length = len(self.data[0])
        self.data = [d + d[:self.block] for d in self.data]
        self.salt = os.urandom(16)
        self.salted = hashlib.pbkdf2_hmac('sha256', args.password.encode(), self.salt, ROUNDS)
        self.ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.ctx.minimum_version = ssl.TLSVersion.TLSv1_2
        self.ctx.set_alpn_protocols([ALPN])
        with tempfile.TemporaryDirectory() as d:
            cert, key = d + '/cert.pem', d + '/key.pem'
            subprocess.run(['openssl', 'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256',
                            '-nodes', '-keyout', key, '-out', cert, '-days', '2', '-subj', '/CN=k4sim'],
                           check=True, capture_output=True)
            self.ctx.load_cert_chain(cert, key)
            with open(cert) as f:
                self.digest = hashlib.sha256(ssl.PEM_cert_to_DER_cert(f.read())).digest()

    def login(self, s, lines):
        first = lines.readline(1024)
        m = re.fullmatch(rb'n=iq,r=([!-+\x2d-~]{16,128})\n', first[len(GS2):])
        if not first.startswith(GS2) or not m:
            return False
        nonce = m[1] + base64.b64encode(os.urandom(24))
        challenge = b'r=' + nonce + b',s=' + base64.b64encode(self.salt) + b',i=%d' % ROUNDS
        s.sendall(challenge + b'\n')
        final = lines.readline(1024)
        bare = b'c=' + base64.b64encode(GS2 + self.digest) + b',r=' + nonce
        if not final.startswith(bare + b',p='):
            return False
        proof = base64.b64decode(final[len(bare) + 3:-1])
        auth = b','.join((first[len(GS2):-1], challenge, bare))
        stored = hashlib.sha256(mac(self.salted, b'Client Key')).digest()
        key = bytes(a ^ b for a, b in zip(proof, mac(stored, auth)))
        if not hmac.compare_digest(hashlib.sha256(key).digest(), stored):
            return False
        s.sendall(b'v=' + base64.b64encode(mac(mac(self.salted, b'Server Key'), auth)) + b'\n')
        return True

    def iq(self, conn):
        with conn:
            conn.settimeout(12)
            with self.ctx.wrap_socket(conn, server_side=True) as s:
                if s.selected_alpn_protocol() != ALPN or not self.busy.acquire(blocking=False):
                    return
                try:
                    if self.login(s, s.makefile('rb')):
                        s.sendall(b'IQ01')
                        self.stream(s)
                finally:
                    self.busy.release()

    def stream(self, s):
        rate, width = self.args.rate, self.args.bits // 8
        start, seq = time.monotonic(), 0
        # FT8 keeps to the clock.
        first = int(time.time() % 15 * rate) * 2 * width if self.args.digital else 0
        epoch = int(time.time() * rate)
        while True:
            seq += 1
            delay = start + seq * BLOCK / rate - time.monotonic()
            if delay > 0:
                time.sleep(delay)
            if self.radio.v['TQ'] or time.monotonic() < self.radio.sending:
                continue
            for c, data in enumerate(self.data):
                if c and not (self.radio.v['SB'] and self.radio.v['#DPM'] == 2):
                    continue
                at = (first + (seq - 1) * self.block) % self.length
                center = self.radio.v['FI$' if c else 'FI']
                block = data[at:at + self.block]
                if self.args.beacons:
                    block = encode(beacon_block(self.noise[c], epoch + (seq - 1) * BLOCK, center, rate), self.args.bits)
                s.sendall(HEADER.pack(b'K4IQ', c, width, seq == 1, rate, center, seq, time.monotonic_ns(),
                                      self.block, 0) + block)

    def cat(self, conn):
        full = False                    # each connection has its own form of answers, and starts with the K3's

        ai = 0
        meters = False
        previous = {}

        def snapshot():
            # Include the automatic return to receive when a message finishes.
            return {**self.radio.v, **self.radio.front, 'TQ': self.radio.answer('TQ')}

        def answer(cmd):
            nonlocal full, ai, meters, previous
            if cmd in ('AI0', 'AI5'):
                ai = int(cmd[-1])
                previous = snapshot()
                return ''
            if cmd == 'AI':
                return f'AI{ai};'
            if cmd in ('SMH0', 'SMH1'):
                meters = cmd == 'SMH1'
                return ''
            if cmd in ('K40', 'K41'):
                full = cmd == 'K41'
                return ''
            if cmd == 'K4':
                return f'K4{int(full)};'
            text = self.radio.answer(cmd)
            if full:
                return text
            text = re.sub(r'^(PA\$?)\d(\d);$', r'\1\2;', text)
            text = re.sub(r'^(RA\$?)(\d\d)(\d);$', lambda m: f"{m[1]}{m[2] if m[3] == '1' else '00'};", text)
            return re.sub(r'^(GT\$?)(\d);$', lambda m: m[1] + {'0': '000', '1': '004', '2': '002'}[m[2]] + ';', text)

        with conn:
            buf = b''
            next_meter = 0
            while True:
                cmds = []
                if select.select([conn], [], [], .02 if ai else None)[0]:
                    part = conn.recv(1024)
                    if not part:
                        break
                    *cmds, buf = (buf + part).split(b';')
                with self.radio.lock:
                    replies = [answer(c.decode('ascii', 'replace')) for c in cmds]
                    if ai == 5:
                        # Each subscriber sees changes by this client and by others.
                        current = snapshot()
                        replies.extend(answer(key) for key, value in current.items() if previous.get(key) != value)
                        previous = current
                        if meters and time.monotonic() >= next_meter:
                            next_meter = time.monotonic() + .1
                            replies.append(answer('SMH'))
                            if current['SB']:
                                replies.append(answer('SMH$'))
                if text := ''.join(replies):
                    conn.sendall(text.encode())


def serve(port, handler):
    listener = socket.create_server(('127.0.0.1', port))

    def guarded(conn):
        try:
            handler(conn)
        except (OSError, ValueError):
            pass

    def loop():
        while True:
            conn, _ = listener.accept()
            threading.Thread(target=guarded, args=(conn,), daemon=True).start()
    threading.Thread(target=loop, daemon=True).start()
    return listener.getsockname()[1]


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--iq-port', type=int, default=10484)
    p.add_argument('--cat-port', type=int, default=9200)
    p.add_argument('--password', default='test')
    p.add_argument('--rate', type=int, default=192000, choices=(48000, 96000, 192000, 384000))
    p.add_argument('--bits', type=int, default=16, choices=(16, 24, 32))
    p.add_argument('--pulses', action='store_true', help='add power-line impulse noise')
    p.add_argument('--cw', action='store_true', help='a CW band with Morse stations; use --rate 48000, it starts slowly')
    p.add_argument('--diversity', action='store_true', help='SUB hears the same as MAIN, on the same frequency')
    p.add_argument('--digital', action='store_true', help='PSK31 on 14.071, FT8 on 14.074 and RTTY on 14.089; use --rate 48000')
    p.add_argument('--beacons', action='store_true', help='the NCDXF beacons, by the clock; use --rate 48000')
    p.add_argument('--receivers', type=int, default=2, choices=(1, 2))
    args = p.parse_args()
    server = Server(args)
    print('ready', serve(args.iq_port, server.iq), serve(args.cat_port, server.cat), flush=True)
    try:
        sys.stdin.read() if not sys.stdin.isatty() else threading.Event().wait()
    except KeyboardInterrupt:
        pass
