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
    return result.stdout if success else result.stderr

def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind+data))

def native_tile():
    raw = b"".join(b"\0" + bytes(v for x in range(256) for v in (x, y, x^y)) for y in range(256))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", 256,256,8,2,0,0,0))
            + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))

def rgba_rows(path):
    # Decode the 8-bit RGBA PNG emitted by the CLI, including OpenCV's adaptive row filters.
    png = path.read_bytes()
    w, h, depth, kind = struct.unpack(">2I2B", png[16:26])
    assert (depth, kind) == (8, 6)
    offset, compressed = 8, bytearray()
    while offset < len(png):
        size, tag = struct.unpack(">I4s", png[offset:offset+8])
        if tag == b"IDAT":
            compressed += png[offset+8:offset+8+size]
        offset += 12 + size
    raw = zlib.decompress(compressed)
    stride = w * 4
    rows = []
    for y in range(h):
        start = y * (1 + stride)
        mode, row = raw[start], bytearray(raw[start+1:start+1+stride])
        for i in range(stride):
            a = row[i-4] if i >= 4 else 0
            b = rows[-1][i] if y else 0
            c = rows[-1][i-4] if y and i >= 4 else 0
            estimate = a+b-c
            paeth = min((a,b,c), key=lambda value: abs(value-estimate))
            row[i] = (row[i] + (0, a, b, (a+b)//2, paeth)[mode]) & 255
        rows.append(row)
    return rows


test_root = Path(__file__).resolve().parents[1] / "tmp"
test_root.mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(dir=test_root) as tmp:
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
    path.write_bytes(data[:16])
    error = run(*args,"--out",out,"--cache",cache,"--offline",success=False).decode("utf-8")
    assert "损坏" in error and "已删除" in error and str(path) in error and not path.exists()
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

    # Every exportable basemap reads its own tile grid, including Baidu's northward row index.
    sources = ["google","amap","amap.electronic","amap.roads","tencent","tencent.electronic",
               "baidu","baidu.electronic","bing","arcgis","tianditu","tianditu.multidate"]
    for source in sources:
        options = ["--record",record,"--radius-m",75,"--zoom",18,"--source",source]
        bounds = json.loads(run(*options,"--locate"))["xyz_pixel_bounds"]
        l,t,r,b = bounds
        folder = work/source
        tiles = folder/"latest" if source == "tianditu.multidate" else folder
        for tx in range(l//256,(r-1)//256+1):
            for row in range(t//256,(b-1)//256+1):
                ty = -row-1 if source.startswith("baidu") else row
                path = tiles/"18"/str(tx)/f"{ty}.png"
                path.parent.mkdir(parents=True,exist_ok=True)
                path.write_bytes(data)
        target = work/(source+"-crop.png")
        run(*options,"--out",target,"--cache",folder,"--offline")
        pixels = rgba_rows(target)
        for dx,dy in [(0,0),(r-l-1,b-t-1)]:
            px,py = (l+dx)%256,(t+dy)%256
            assert pixels[dy][4*dx:4*dx+4] == bytes((px,py,px^py,255)), source

    center = origin["center_wgs84"]
    def feature(layer, kind, coords):
        return {"type":"Feature","properties":{"layer":layer,"name":"测试"},
                "geometry":{"type":kind,"coordinates":coords}}
    def local(provider, features):
        path = work/(provider+".geojson")
        path.write_text(json.dumps({"type":"FeatureCollection","features":features}),encoding="utf-8")
        return path

    # Two providers have different filters. The outside point and unselected layers must not leak.
    points = local("points", [feature("poi","Point",center),feature("poi","Point",[116.5,39.9]),
                              feature("building","Polygon",[ring+[ring[0]]])])
    roads = local("roads", [feature("road","LineString",[ring[0],center]),
                            feature("poi","Point",center)])
    selection = ["--gis-baidu",points,"--gis-tencent",roads,"--types","baidu:point,tencent:road"]
    vectors = work/"vector-only.geojson"
    run(*args,"--offline","--geojson",vectors,*selection)
    collection = json.loads(vectors.read_bytes())
    assert collection["coordinateSystem"] == "WGS84"
    assert sorted((f["properties"]["provider"],f["geometry"]["type"])
                  for f in collection["features"]) == [("baidu","Point"),("tencent","LineString")]
    assert {f["properties"]["gis_category"] for f in collection["features"]} == {"point", "road"}
    assert all(f["properties"]["name"] == "测试" for f in collection["features"])
    assert not vectors.with_suffix(".png").exists()

    styled = work/"styled.png"
    colors = ["--color","point=#FF0000","--color","baidu:point=#12AB3480",
              "--color","road=#FFCC00"]
    run(*args,"--source","none","--out",styled,"--offline",*selection,*colors)
    rows = rgba_rows(styled)
    assert any(bytes.fromhex("12ab3480") == row[i:i+4] for row in rows for i in range(0,len(row),4))
    assert any(0 in row[3::4] for row in rows)
    assert not styled.with_suffix(".gis.png").exists()

    combined = work/"combined.png"
    run(*args,"--out",combined,"--cache",cache,"--offline",*selection,*colors,
        "--geojson",combined.with_suffix(".geojson"))
    assert combined.with_suffix(".gis.png").read_bytes() != combined.read_bytes()
    assert json.loads(combined.with_suffix(".geojson").read_bytes()) == collection

    # A vector-only request can cover an area exceeding the raster pixel limit.
    empty = work/"empty.geojson"
    run("--record",record,"--zoom",22,"--radius-m",5000,"--geojson",empty,
        "--gis-baidu",points,"--types","green","--offline")
    assert json.loads(empty.read_bytes())["features"] == []
    conflicting = work/"conflict.png"
    run(*args,"--source","none","--out",conflicting,"--geojson",vectors,*selection,success=False)
    assert not conflicting.exists() and not conflicting.with_suffix(".json").exists()
    run(*args,"--geojson",work/"invalid.geojson","--download-gis","baidu","--offline",success=False)
    run(*args,"--out",conflicting,*selection,"--color","road=#00XX00",success=False)
    assert not list(work.rglob("*.partial"))
