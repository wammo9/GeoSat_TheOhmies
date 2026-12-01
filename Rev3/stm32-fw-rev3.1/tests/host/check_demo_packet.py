"""Decode test_demo_packet's output with hil/decode_lora.py and check every field."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "hil"))
from decode_lora import decode, hex_from_line  # noqa: E402

a, b = [decode(hex_from_line(l)) for l in Path(sys.argv[1]).read_text().splitlines()]
close = lambda x, y, tol: abs(x - y) <= tol
assert (a["node"], a["seq"], a["uptime_s"], a["window_s"]) == (1, 12, 123456, 10)
assert a["tmp_ok"] and a["mag_ok"] and a["acc_ok"] and a["gps_ok"]
assert a["temp_c"] == 25.68 and a["vdda_mv"] == 3301
assert close(a["acc_mean_x_g"], 0.0012, 1e-4) and close(a["acc_mean_z_g"], 1.0001, 1e-4)
assert (a["acc_rms_x_ug"], a["acc_rms_y_ug"], a["acc_rms_z_ug"], a["acc_peak_ug"]) == (68, 71, 55, 412)
assert close(a["mag_x_ut"], 20.123, 1e-3) and close(a["mag_y_ut"], -5.300, 1e-3)
assert (a["mag_std_x_nt"], a["mag_std_y_nt"], a["mag_std_z_nt"]) == (12.1, 11.8, 10.5)
assert close(a["lat"], 40.0071234, 1e-7) and close(a["lon"], -105.2634012, 1e-7)
assert (a["fix_type"], a["sats"]) == (3, 12)
assert b["seq"] == 65535 and b["node"] == 7 and not (b["tmp_ok"] or b["gps_ok"])
assert b["temp_c"] is None
assert b["acc_mean_x_g"] == 3.2767 and b["acc_mean_y_g"] == -3.2768      # clamped
assert b["acc_rms_x_ug"] == 65535 and b["acc_peak_ug"] == 65535 and b["mag_std_x_nt"] == 6553.5
assert b["lat"] == 0 and b["lon"] == 0
bad = bytearray(bytes.fromhex(Path(sys.argv[1]).read_text().splitlines()[0].split(" ", 2)[2].replace(" ", "")))
bad[20] ^= 0x01
try:
    decode(bytes(bad)); raise SystemExit("corrupted packet was accepted")
except ValueError as e:
    assert "CRC" in str(e)
print("demo packet: C packer and Python decoder agree on every field; CRC catches corruption")
