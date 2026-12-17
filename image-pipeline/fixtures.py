"""Small synthetic codec fixtures for the host tests (Pillow + ffmpeg)."""
from pathlib import Path
import subprocess
from PIL import Image

out = Path(__file__).resolve().parent / "build/fixtures"
out.mkdir(exist_ok=True)
red = Image.new("RGB", (64, 32), (255, 0, 0))
green = Image.new("RGB", red.size, (0, 255, 0))
color = red.copy()
color.paste((0, 0, 255), (0, 16, 64, 32))
for ext in ["png", "jpg", "gif", "webp"]:
    color.save(out / f"color.{ext}", lossless=True)
for ext in ["gif", "webp"]:
    red.save(out / f"anim.{ext}", save_all=True, append_images=[green], duration=[80, 120], lossless=True)
Image.new("RGBA", red.size, (255, 0, 0, 128)).save(out / "alpha.png")
large = Image.linear_gradient("L").resize((2048, 1024)).convert("RGB")
large.save(out / "large.jpg", quality=90)
large.putalpha(Image.linear_gradient("L").resize(large.size))
large.save(out / "large.png")
subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", out / "color.png",
                "-pix_fmt", "yuv420p", "-c:v", "libaom-av1", "-still-picture", "1",
                out / "color.avif"], check=True)
for ext in ["png", "jpg", "gif", "webp", "avif"]:
    (out / f"bad.{ext}").write_bytes((out / f"color.{ext}").read_bytes()[:26])
