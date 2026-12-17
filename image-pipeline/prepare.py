"""Fetch verified sources and build dav1d in an ignored, target-specific folder."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import urllib.request

root = Path(__file__).resolve().parent
build = root / "build"
deps = build / "deps"
sources = {
    "resize": ("nothings/stb_image_resize/a4f303e34a92d1410d510cbe85a1781ce4b8c9fd", "4dbb10deec4551c1fba0e3f88eed4b215de746e0c66b600324da08090f365d2a"),
    "etcpak": ("wolfpld/etcpak/3d716e1550023dc5ff8b602636af8b76584e0b66", "f15d027ad7ca6e924cb017d97245c88e1313da952b3a193f9020bab6f849d7c1"),
    "stb": ("nothings/stb/21866938dc8288aec83f31bb02e655a0d3847cd7", "53acae7521c3456309e5ca44a738819040e2c458b1a8e808d2950abbea5e146c"),
    "webp": ("webmproject/libwebp/v1.6.0", "93a852c2b3efafee3723efd4636de855b46f9fe1efddd607e1f42f60fc8f2136"),
    "dav1d": ("videolan/dav1d/1.5.3", "cbe212b02faf8c6eed5b6d55ef8a6e363aaab83f15112e960701a9c3df813686"),
    "avif": ("AOMediaCodec/libavif/v1.3.0", "0a545e953cc049bf5bcf4ee467306a2f113a75110edf59e61248873101cd26c1"),
    "gif": ("https://deb.debian.org/debian/pool/main/g/giflib/giflib_5.2.2.orig.tar.gz", "be7ffbd057cadebe2aa144542fd90c6838c6a083b5e8a9048b8ee3b66b29d5fb"),
}


def fetch(name):
    url, digest = sources[name]
    if not url.startswith("https:"):
        repo, rev = url.rsplit("/", 1)
        url = f"https://codeload.github.com/{repo}/tar.gz/{rev}"
    dest = deps / name
    dest.mkdir(parents=True, exist_ok=True)
    stamp = dest / ".source"
    if stamp.exists() and stamp.read_text() == digest:
        return
    archive = deps / (name + ".tgz")
    if not archive.exists() or hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
        with urllib.request.urlopen(url, timeout=90) as response:
            archive.write_bytes(response.read())
    if hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
        raise ValueError(f"Invalid source checksum for {name}")
    subprocess.run(["tar", "-xf", archive, "-C", dest, "--strip-components", "1"], check=True)
    stamp.write_text(digest)


def prepare(target):
    for name in sources:
        if name != "gif" or target == "host":
            fetch(name)
    out = build / target
    out.mkdir(exist_ok=True)
    args = ["--default-library=static", "--buildtype=release", "-Denable_tools=false",
            "-Denable_tests=false", "-Db_staticpic=true", "--libdir=lib",
            "--prefix=" + str(out / "prefix")]
    if target == "android":
        ndk = root.parent / "ndkpath.txt"
        path = Path(ndk.read_text().strip() if ndk.exists() else os.environ["ANDROID_NDK_HOME"])
        tools = next((path / "toolchains/llvm/prebuilt").glob("*/bin")).as_posix()
        cross = out / "android.ini"
        cross.write_text(f"""[binaries]
c = ['{tools}/clang', '--target=aarch64-linux-android24']
ar = '{tools}/llvm-ar'
strip = '{tools}/llvm-strip'
[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
""")
        args += ["--cross-file", str(cross)]
    else:
        args += ["-Denable_asm=false"]
    meson = [sys.executable, "-m", "mesonbuild.mesonmain"]
    subprocess.run(meson + ["setup", out / "dav1d", deps / "dav1d", *args], check=True)
    subprocess.run(meson + ["install", "-C", out / "dav1d"], check=True)


if __name__ == "__main__":
    if sys.argv[1:] not in (["host"], ["android"]):
        sys.exit("Usage: python prepare.py android|host")
    prepare(sys.argv[1])
