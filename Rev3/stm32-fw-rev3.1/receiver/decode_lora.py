#!/usr/bin/env python3
"""Decode GeoSat demo LoRa packets (Rev 3.1) received by the E32 receiver.

The node sends one 58-byte binary packet every window (layout in
src/app/demo_packet.h). The Arduino receiver (receiver/ReceiveRF_Packets.ino)
prints each packet it hears as one line of hex:

    PKT 58 D1 01 0C 00 ...

This script reads those lines from the receiver's USB serial port, checks the
CRC, decodes the fields, prints one line per packet, and logs every packet to
receiver/results/lora_<date_time>/packets.csv. Gaps in the sequence number are reported
as lost packets.

Standalone: needs only Python 3.10+ and pyserial (pip install pyserial).
Run from this folder:

    python decode_lora.py --port /dev/tty.usbmodem1101     # live, from the receiver
    python decode_lora.py --hex "D1 01 0C 00 ..."          # decode one packet by hand
    python decode_lora.py --from-file receiver_log.txt     # decode a saved receiver log

Find the receiver's port with: ls /dev/cu.usb*   (it's the Arduino, not the Nucleo)
"""
import argparse
import csv
import re
import struct
import sys
from datetime import datetime
from pathlib import Path

RESULTS_ROOT = Path(__file__).resolve().parent / "results"   # receiver/results/

PACKET_TYPE = 0xD1
PACKET_LEN = 58
FMT = "<BBHIBBhH3h3HH3i3HiiBBH"          # must match demo_packet.h
assert struct.calcsize(FMT) == PACKET_LEN
G = 9.80665
FIELDS = ["seq", "node", "uptime_s", "window_s", "temp_c", "vdda_mv",
          "acc_mean_x_g", "acc_mean_y_g", "acc_mean_z_g",
          "acc_rms_x_ug", "acc_rms_y_ug", "acc_rms_z_ug", "acc_peak_ug",
          "mag_x_ut", "mag_y_ut", "mag_z_ut", "mag_std_x_nt", "mag_std_y_nt", "mag_std_z_nt",
          "lat", "lon", "fix_type", "sats", "tmp_ok", "mag_ok", "acc_ok", "gps_ok"]


def banner(title: str) -> None:
    print("\n" + "=" * 64 + f"\n  {title}\n" + "=" * 64)


def make_results_dir(out: str | None) -> Path:
    path = Path(out) if out else RESULTS_ROOT / f"lora_{datetime.now():%Y%m%d_%H%M%S}"
    path.mkdir(parents=True, exist_ok=True)
    return path


def write_csv(path: Path, rows: list[dict], fields: list[str]) -> None:
    with open(path, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        w.writerows(rows)


def crc16(data: bytes) -> int:
    """CRC-16/CCITT-FALSE, same as demo_crc16() on the node."""
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def decode(pkt: bytes) -> dict:
    """Bytes -> dict of physical values. Raises ValueError on a bad packet."""
    if len(pkt) != PACKET_LEN:
        raise ValueError(f"length {len(pkt)}, expected {PACKET_LEN}")
    if pkt[0] != PACKET_TYPE:
        raise ValueError(f"type 0x{pkt[0]:02X}, expected 0x{PACKET_TYPE:02X}")
    v = struct.unpack(FMT, pkt)
    if crc16(pkt[:-2]) != v[-1]:
        raise ValueError("CRC mismatch (corrupted in the air or on the serial link)")
    (_, node, seq, uptime, flags, window, temp, vdda,
     amx, amy, amz, arx, ary, arz, apeak,
     mx, my, mz, msx, msy, msz, lat, lon, fix, sats, _) = v
    d = dict(node=node, seq=seq, uptime_s=uptime, window_s=window,
             tmp_ok=bool(flags & 1), mag_ok=bool(flags & 2), acc_ok=bool(flags & 4),
             gps_ok=bool(flags & 8),
             temp_c=None if temp == -32768 else temp / 100, vdda_mv=vdda,
             acc_mean_x_g=amx / 1e4, acc_mean_y_g=amy / 1e4, acc_mean_z_g=amz / 1e4,
             acc_rms_x_ug=arx, acc_rms_y_ug=ary, acc_rms_z_ug=arz, acc_peak_ug=apeak,
             mag_x_ut=mx / 1e3, mag_y_ut=my / 1e3, mag_z_ut=mz / 1e3,
             mag_std_x_nt=msx / 10, mag_std_y_nt=msy / 10, mag_std_z_nt=msz / 10,
             lat=lat / 1e7, lon=lon / 1e7, fix_type=fix, sats=sats)
    return d


def summary(d: dict) -> str:
    s = f"#{d['seq']:<5} node {d['node']} t={d['uptime_s']}s "
    s += f"T={d['temp_c']:.2f}C " if d["tmp_ok"] and d["temp_c"] is not None else "T=-- "
    s += f"V={d['vdda_mv']}mV "
    if d["acc_ok"]:
        # mean only on screen; rms and peak are still logged in packets.csv
        s += f"acc X={d['acc_mean_x_g']:.4f} Y={d['acc_mean_y_g']:.4f} Z={d['acc_mean_z_g']:.4f} g "
    if d["mag_ok"]:
        s += (f"B {d['mag_x_ut']:.2f},{d['mag_y_ut']:.2f},{d['mag_z_ut']:.2f}uT "
              f"(std {d['mag_std_x_nt']:.0f}/{d['mag_std_y_nt']:.0f}/{d['mag_std_z_nt']:.0f}nT) ")
    s += (f"GPS {d['lat']:.6f},{d['lon']:.6f} {d['fix_type']}D {d['sats']}sats"
          if d["gps_ok"] else f"GPS nofix {d['sats']}sats")
    return s


def hex_from_line(line: str) -> bytes | None:
    """'PKT 58 D1 01 ...' (or bare hex) -> bytes; None if the line isn't a packet."""
    line = line.strip()
    m = re.match(r"PKT\s+(\d+)\s+(.*)", line)
    body = m.group(2) if m else line
    if not re.fullmatch(r"(?:[0-9A-Fa-f]{2}\s*)+", body):
        return None
    return bytes.fromhex(body.replace(" ", ""))


class Session:
    def __init__(self, out: Path | None):
        self.rows, self.last_seq, self.last_uptime, self.lost, self.bad, self.out = [], None, 0, 0, 0, out
        self.buf = bytearray()   # bytes waiting to form a packet
        self.junk = 0            # bytes thrown away (noise, broken packets)

    def feed(self, chunk: bytes) -> None:
        """Add bytes from one PKT line. The receiver can split a packet over several
        lines (e.g. 1 B + 21 B + 36 B), so glue the pieces together and pull out every
        58-byte run that starts with the type byte and passes the CRC."""
        self.buf += chunk
        while True:
            start = self.buf.find(PACKET_TYPE)
            if start < 0:
                self.junk += len(self.buf)
                self.buf.clear()
                return
            if start:
                self.junk += start
                del self.buf[:start]
            if len(self.buf) < PACKET_LEN:
                return                                    # wait for the rest
            cand = bytes(self.buf[:PACKET_LEN])
            if crc16(cand[:-2]) == struct.unpack_from("<H", cand, PACKET_LEN - 2)[0]:
                del self.buf[:PACKET_LEN]
                self.handle(cand)
            else:
                self.junk += 1                            # not a real start: skip one byte
                del self.buf[:1]

    def handle(self, raw: bytes) -> None:
        try:
            d = decode(raw)
        except ValueError as e:
            self.bad += 1
            print(f"  ! bad packet ({len(raw)} B): {e}")
            return
        if self.last_seq is not None:
            if d["uptime_s"] < self.last_uptime:          # node rebooted: seq starts over
                print(f"  ! node restarted (uptime {self.last_uptime}s -> {d['uptime_s']}s)")
            elif d["seq"] == self.last_seq:
                print(f"  ! duplicate of #{d['seq']}, ignored")
                return
            else:
                gap = (d["seq"] - self.last_seq - 1) % 65536
                if gap:
                    self.lost += gap
                    print(f"  ! {gap} packet(s) lost before #{d['seq']}")
        self.last_seq, self.last_uptime = d["seq"], d["uptime_s"]
        self.rows.append(d)
        print(summary(d))
        if self.out:
            write_csv(self.out / "packets.csv", self.rows, FIELDS)

    def report(self) -> None:
        total = len(self.rows) + self.lost
        print(f"\n{len(self.rows)} packets decoded, {self.lost} lost, {self.junk + len(self.buf)} junk bytes"
              + (f"  ({100 * len(self.rows) / total:.0f}% delivered)" if total else ""))
        if self.out and self.rows:
            print(f"CSV: {self.out / 'packets.csv'}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    src = p.add_mutually_exclusive_group(required=True)
    src.add_argument("--port", help="the E32 receiver's serial port (the Arduino)")
    src.add_argument("--hex", help="decode one packet given as hex")
    src.add_argument("--from-file", help="decode every PKT line in a saved receiver log")
    p.add_argument("--baud", type=int, default=9600, help="receiver serial baud (default 9600)")
    p.add_argument("--out", help="results folder (default results/lora_<date_time>)")
    args = p.parse_args()

    if args.hex:
        raw = hex_from_line(args.hex)
        if raw is None:
            sys.exit("not hex")
        d = decode(raw)
        for k in FIELDS:
            print(f"  {k:<14} {d[k]}")
        return

    banner("GEOSAT DEMO LORA PACKETS")
    s = Session(make_results_dir(args.out))
    try:
        if args.from_file:
            for line in Path(args.from_file).read_text(errors="replace").splitlines():
                raw = hex_from_line(line)
                if raw is not None:
                    s.feed(raw)
        else:
            import serial
            print(f"Listening on {args.port} @ {args.baud}. Ctrl-C to stop.\n")
            with serial.Serial(args.port, args.baud, timeout=1) as port:
                while True:
                    line = port.readline().decode(errors="replace")
                    raw = hex_from_line(line) if line.startswith("PKT") else None
                    if raw is not None:
                        s.feed(raw)
                    elif line.strip():
                        print(f"  (receiver) {line.strip()}")
    except KeyboardInterrupt:
        pass
    s.report()


if __name__ == "__main__":
    main()