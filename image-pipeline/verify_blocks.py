"""Decode the host test ETC payloads with an independent implementation."""
from pathlib import Path
import texture2ddecoder as decoder

fixtures = Path(__file__).resolve().parent / "build/fixtures"


def pixel(data, width, x, y):
    # The reference decoder returns BGRA.
    i = (y * width + x) * 4
    b, g, r, a = data[i:i + 4]
    return r, g, b, a


for ext in ("png", "jpg", "webp", "gif", "avif"):
    blocks = (fixtures / f"color.{ext}.etc1").read_bytes()
    for width, height in [(16, 8), (8, 4), (4, 2), (2, 1), (1, 1)]:
        size = ((width + 3) // 4) * ((height + 3) // 4) * 8
        data = decoder.decode_etc1(blocks[:size], width, height)
        assert len(data) == width * height * 4
        if height >= 4:
            assert pixel(data, width, 0, 0)[2] > 180, ext
            assert pixel(data, width, 0, height - 1)[0] > 180, ext
        blocks = blocks[size:]
    assert not blocks

blocks = (fixtures / "alpha.etc2").read_bytes()
for width, height in [(9, 7), (4, 3), (2, 1), (1, 1)]:
    size = ((width + 3) // 4) * ((height + 3) // 4) * 16
    data = decoder.decode_etc2a8(blocks[:size], width, height)
    for y in range(height):
        for x in range(width):
            r, g, b, a = pixel(data, width, x, y)
            assert r > 240 and g < 15 and b < 15 and abs(a - 128) <= 3, (r, g, b, a)
    blocks = blocks[size:]
assert not blocks

for ext in ("gif", "webp"):
    data = decoder.decode_etc1((fixtures / f"anim.{ext}.etc1").read_bytes(), 40, 16)
    assert pixel(data, 40, 1, 1)[0] > 240
    assert pixel(data, 40, 21, 1)[1] > 240
print("ETC1 and ETC2 reference decode passed")
