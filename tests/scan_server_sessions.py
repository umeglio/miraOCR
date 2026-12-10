import http.client
import os
import socket
import subprocess
import time
import urllib.parse
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SERVER = ROOT / "build" / ("miraocr_web.exe" if os.name == "nt" else "miraocr_web")
WIDTH, HEIGHT = 1080, 500
L = ("0001101", "0011001", "0010011", "0111101", "0100011", "0110001", "0101111", "0111011", "0110111", "0001011")
G = ("0100111", "0110011", "0011011", "0100001", "0011101", "0111001", "0000101", "0010001", "0001001", "0010111")
R = ("1110010", "1100110", "1101100", "1000010", "1011100", "1001110", "1010000", "1000100", "1110100", "1110010")
PARITY = ("LLLLLL", "LLGLGG", "LLGGLG", "LLGGGL", "LGLLGG", "LGGLLG", "LGGGLL", "LGLGLG", "LGLGGL", "LGGLGL")


def ean13(seed):
    check = (10 - sum(int(ch) * (3 if i % 2 else 1) for i, ch in enumerate(seed)) % 10) % 10
    code = seed + str(check)
    bits = "101"
    for i, ch in enumerate(code[1:7]):
        bits += (L if PARITY[int(code[0])][i] == "L" else G)[int(ch)]
    bits += "01010"
    for ch in code[7:]:
        bits += R[int(ch)]
    return code, bits + "101"


def image(seed, top=130):
    code, bits = ean13(seed)
    pixels = bytearray(b"\xff" * (WIDTH * HEIGHT))
    for i, bit in enumerate(bits):
        if bit == "1":
            for y in range(top, top + 96):
                start = y * WIDTH + 64 + i * 4
                pixels[start:start + 4] = b"\x00" * 4
    return code, bytes(pixels)


def scan(mode, body, session_id=None, width=WIDTH, height=HEIGHT):
    params = {"width": width, "height": height, "mode": mode}
    if session_id is not None:
        params["session_id"] = session_id
    connection = http.client.HTTPConnection("127.0.0.1", 8765, timeout=20)
    try:
        connection.request("POST", "/scan?" + urllib.parse.urlencode(params), body,
                           {"Content-Type": "application/octet-stream"})
        response = connection.getresponse()
        import json
        return response.status, json.loads(response.read())
    finally:
        connection.close()


def has(payload, code):
    return any(item["text"] == code for item in payload["codes"])


def test():
    a, frame_a = image("590123412345")
    b, frame_b = image("590123412346")
    id_a, id_b = str(uuid.UUID(int=1)), str(uuid.UUID(int=2))
    status, first_a = scan("ar", frame_a, id_a)
    assert status == 200 and first_a["full_scan"] and has(first_a, a), (status, first_a)
    status, first_b = scan("ar", frame_b, id_b)
    assert status == 200 and first_b["full_scan"] and has(first_b, b) and not has(first_b, a), (status, first_b)
    status, single = scan("single", frame_b, id_a)
    assert status == 200 and single["full_scan"] and has(single, b) and single["codes"] == single["detections"], (status, single)
    status, legacy_single = scan("single", frame_b)
    assert status == 200 and has(legacy_single, b), (status, legacy_single)
    status, second_a = scan("ar", frame_a, id_a)
    assert status == 200 and not second_a["full_scan"] and has(second_a, a) and not has(second_a, b), (status, second_a)
    status, second_b = scan("ar", frame_b, id_b)
    assert status == 200 and not second_b["full_scan"] and has(second_b, b) and not has(second_b, a), (status, second_b)
    status, vanished = scan("ar", b"\xff" * (WIDTH * HEIGHT), id_a)
    assert status == 200 and has(vanished, a) and vanished["detections"] == [], (status, vanished)
    status, invalid = scan("ar", frame_a, "not-an-id")
    assert status == 400, (status, invalid)
    status, missing = scan("ar", frame_a)
    assert status == 400, (status, missing)
    for i in range(3, 33):
        status, _ = scan("ar", b"\xff" * 4096, str(uuid.UUID(int=i)), 64, 64)
        assert status == 200, (i, status)
    status, full = scan("ar", b"\xff" * 4096, str(uuid.UUID(int=33)), 64, 64)
    assert status == 503, (status, full)
    status, still_active = scan("ar", frame_b, id_b)
    assert status == 200 and has(still_active, b), (status, still_active)
    print("OK: AR A/B alternati, single non invasiva, detection/tracce distinte, ID validati, limite 32")


process = subprocess.Popen([str(SERVER)], cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
try:
    for _ in range(50):
        if process.poll() is not None:
            raise RuntimeError(f"server terminato: {process.stderr.read().decode(errors='replace')}")
        try:
            with socket.create_connection(("127.0.0.1", 8765), timeout=0.1):
                break
        except OSError:
            time.sleep(0.1)
    else:
        raise RuntimeError("server non pronto")
    test()
finally:
    process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()
