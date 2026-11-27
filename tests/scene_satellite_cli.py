"""Exercise record parsing and native-pixel round trips without a network or Python packages."""
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

exe = Path(sys.argv[1]).resolve()

def run(*args, success=True):
    result = subprocess.run([str(exe), *map(str, args)], capture_output=True)
    assert (result.returncode == 0) == success, result.stderr.decode("utf-8", "replace")
    return result.stdout

def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind+data))

def native_tile():
    raw = b"".join(b"\0" + bytes(v for x in range(256) for v in (x, y, x^y)) for y in range(256))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", 256,256,8,2,0,0,0))
            + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))

with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    record = work/"转换记录.txt"
    record.write_text("中心坐标 (WGS84): 116.418221, 39.889013\n", encoding="utf-8-sig")
    args = ["--record",record,"--radius-m",2,"--zoom",22]
    origin = json.loads(run(*args,"--locate"))
    assert max(abs(a-b) for a,b in zip(origin["center_wgs84"],[116.418221,39.889013])) < 1e-8
    shifted = json.loads(run(*args,"--x-cm",10000,"--y-cm",10000,"--locate"))
    assert shifted["center_wgs84"][0] > 116.418221 and shifted["center_wgs84"][1] < 39.889013
    out = work/"院落.png"
    cache = work/"缓存"
    run(*args,"--out",out,"--cache",cache,"--offline",success=False)
    assert not out.exists() and not out.with_suffix(".json").exists()
    left,top,right,bottom=origin["xyz_pixel_bounds"]
    data=native_tile()
    for x in range(left//256,(right-1)//256+1):
        for y in range(top//256,(bottom-1)//256+1):
            path=cache/"22"/str(x)/f"{y}.png"
            path.parent.mkdir(parents=True,exist_ok=True)
            path.write_bytes(data)
    props={"layer":"building","height_m":16}
    ring=[q["wgs84"] for q in origin["corners"]]
    gis=work/"建筑.geojson"
    gis.write_text(json.dumps({"type":"FeatureCollection","coordinateSystem":"WGS84","features":[{
        "type":"Feature","geometry":{"type":"Polygon","coordinates":[ring+[ring[0]]]},"properties":props}]}))
    run(*args,"--out",out,"--cache",cache,"--offline","--gis-tencent",gis)
    assert out.exists() and out.with_suffix(".gis.png").exists()
    assert struct.unpack(">II",out.read_bytes()[16:24])==(right-left,bottom-top)
    features=json.loads(out.with_suffix(".json").read_bytes())["building_features"]
    assert len(features)==1 and features[0]["height_value"]==16 and features[0]["height_unit"]=="m"
    run(*args,"--out",out,"--cache",cache,"--offline",success=False)
    run("--center-lon","nan","--center-lat",40,"--locate",success=False)
