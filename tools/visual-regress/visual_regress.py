#!/usr/bin/env python3
"""Visual regression for the native renderer (docs/VISUAL_REGRESSION.md).

  visual_regress.py report  --fifa99 BIN [--ref-dir DIR] [--out DIR] [--only ID,...]
      render every manifest scene at 640x480, compare against original-game captures (reference id ->
      DIR/<id>.png), write side-by-side / diff / edge-overlay PNGs + report.md + report.html to --out.
  visual_regress.py golden  --fifa99 BIN [--update]
      native-vs-native: render the `golden` scenes, compare a pixel hash + coarse signature with golden.json.
      Exit 0 pass, 1 fail, 77 skip (no F99_GAME_DIR / no Vulkan / no numpy+Pillow).

Only hashes and metrics go into the repo: renders contain original game textures.
Needs numpy and Pillow. F99_GAME_DIR must point at the game data (CD tree).
"""
import argparse, hashlib, html, json, os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO_GENERATED = os.path.normpath(os.path.join(HERE, "..", "..", "..", "generated"))
W, H = 640, 480
SKIP = 77

try:
    import numpy as np
    from PIL import Image
except ImportError as e:  # golden test must skip, not fail, on hosts without the deps
    print(f"visual-regress: {e}; skipping", file=sys.stderr)
    sys.exit(SKIP)


def load_manifest():
    with open(os.path.join(HERE, "manifest.json")) as f:
        return json.load(f)["scenes"]


def render(fifa99, scene, out_png):
    """Render one scene with fifa99; returns None on success, 'skip' when there is no Vulkan device."""
    width, height = scene.get("size", (W, H))
    # Never mistake a previous capture for evidence from this invocation.
    with tempfile.TemporaryDirectory(dir=os.path.dirname(out_png)) as tmp:
        png = os.path.join(tmp, "frame.png")
        cmd = [fifa99, "--width", str(width), "--height", str(height), "--screenshot", png] + scene["args"]
        if "tick" in scene:
            tick = scene["tick"]
            cmd += ["--match-ticks", str(tick), "--match-shots", str(tick)]
            png = os.path.join(tmp, f"frame_t{tick:06d}.png")
        p = subprocess.run(cmd, capture_output=True, text=True)
        log = p.stdout + p.stderr
        if p.returncode != 0 or not os.path.exists(png):
            if "no Vulkan" in log:
                return "skip"
            raise RuntimeError(f"{scene['id']}: fifa99 exited {p.returncode}\n{' '.join(cmd)}\n{log}")
        if scene.get("ray_query") and "ray query on" not in log:
            raise RuntimeError(f"{scene['id']}: ray query unavailable; cannot use a fallback as RT evidence")
        with Image.open(png) as image:
            if image.size != (width, height):
                raise RuntimeError(f"{scene['id']}: expected {width}x{height}, got {image.size}")
        os.replace(png, out_png)
    return None


def rgb(path):
    img = Image.open(path).convert("RGB")
    if img.size != (W, H):
        img = img.resize((W, H), Image.BILINEAR)
    return np.asarray(img, dtype=np.float64)


def luma(a):
    return a @ np.array([0.299, 0.587, 0.114])


# ---- metrics -------------------------------------------------------------------------------------

def psnr(a, b):
    mse = np.mean((a - b) ** 2)
    return float("inf") if mse == 0 else 10 * np.log10(255.0 ** 2 / mse)


def box(x, r):
    """Mean over a (2r+1)^2 window via summed-area table (edges clamped by padding)."""
    p = np.pad(x, r + 1, mode="edge")
    s = p.cumsum(0).cumsum(1)
    k = 2 * r + 1
    return (s[k:, k:] - s[:-k, k:] - s[k:, :-k] + s[:-k, :-k])[: x.shape[0], : x.shape[1]] / (k * k)


def ssim(a, b, r=3):
    """Luma SSIM with a 7x7 box window (Wang et al. constants)."""
    x, y = luma(a), luma(b)
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2
    mx, my = box(x, r), box(y, r)
    vx, vy, cxy = box(x * x, r) - mx * mx, box(y * y, r) - my * my, box(x * y, r) - mx * my
    m = ((2 * mx * my + c1) * (2 * cxy + c2)) / ((mx * mx + my * my + c1) * (vx + vy + c2))
    return float(m.mean())


def sobel(l):
    p = np.pad(l, 1, mode="edge")
    gx = (p[:-2, 2:] + 2 * p[1:-1, 2:] + p[2:, 2:]) - (p[:-2, :-2] + 2 * p[1:-1, :-2] + p[2:, :-2])
    gy = (p[2:, :-2] + 2 * p[2:, 1:-1] + p[2:, 2:]) - (p[:-2, :-2] + 2 * p[:-2, 1:-1] + p[:-2, 2:])
    return np.hypot(gx, gy)


def framing_fit(ref, nat):
    """Best similarity (uniform scale about the image centre + translation) mapping native onto the
    original, by FFT normalised cross-correlation of edge maps at 1/2 resolution.
    Returns (scale, dx, dy, ncc): scale > 1 = original shows things larger than native (native too wide/far).
    ponytail: brute-force scale sweep, no rotation; fine for framing deltas up to ~2x."""
    def edges(a):
        e = sobel(luma(a))[::2, ::2]
        e = np.minimum(e, np.percentile(e, 99))
        return e - e.mean()
    er = edges(ref)
    h, w = er.shape
    best = (1.0, 0.0, 0.0, -1.0)
    nat_img = Image.fromarray(np.clip(nat, 0, 255).astype(np.uint8))
    Fr = np.fft.rfft2(er)
    for s in np.exp(np.linspace(np.log(0.5), np.log(2.0), 49)):
        sw, sh = int(round(W * s)), int(round(H * s))
        scaled = np.asarray(nat_img.resize((sw, sh), Image.BILINEAR), dtype=np.float64)
        canvas = np.zeros((H, W, 3))
        # paste centred, cropping or padding
        ox, oy = (W - sw) // 2, (H - sh) // 2
        sx0, sy0 = max(0, -ox), max(0, -oy)
        dx0, dy0 = max(0, ox), max(0, oy)
        cw, ch = min(sw - sx0, W - dx0), min(sh - sy0, H - dy0)
        canvas[dy0:dy0 + ch, dx0:dx0 + cw] = scaled[sy0:sy0 + ch, sx0:sx0 + cw]
        en = edges(canvas)
        cc = np.fft.irfft2(Fr * np.conj(np.fft.rfft2(en)), s=er.shape)
        cc /= (np.linalg.norm(er) * np.linalg.norm(en) + 1e-9)
        iy, ix = np.unravel_index(np.argmax(cc), cc.shape)
        v = cc[iy, ix]
        if v > best[3]:
            dy = iy if iy <= h // 2 else iy - h
            dx = ix if ix <= w // 2 else ix - w
            best = (float(s), float(dx * 2), float(dy * 2), float(v))
    return best


def region_stats(ref, nat, rect):
    x, y, w, h = rect
    a, b = ref[y:y + h, x:x + w], nat[y:y + h, x:x + w]
    return {"psnr": psnr(a, b), "ssim": ssim(a, b), "mad": float(np.abs(a - b).mean()),
            "mean_ref": [round(float(v), 1) for v in a.reshape(-1, 3).mean(0)],
            "mean_nat": [round(float(v), 1) for v in b.reshape(-1, 3).mean(0)]}


def gamma_fit(ref, nat):
    """Exponent g with (nat/255)^g ~ ref/255 over mid-tone pixels (luma 16..240 in both);
    g > 1 = native is brighter than the original in mid-tones."""
    x, y = luma(nat) / 255, luma(ref) / 255
    m = (x > 0.06) & (x < 0.94) & (y > 0.06) & (y < 0.94)
    if m.sum() < 1000:
        return None
    lx, ly = np.log(x[m]), np.log(y[m])
    return float((lx * ly).sum() / (lx * lx).sum())


# ---- images --------------------------------------------------------------------------------------

def save(a, path):
    Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)).save(path)


def diff_heat(ref, nat):
    """|diff| x3 as black -> red -> yellow."""
    d = np.clip(np.abs(ref - nat).mean(2) * 3, 0, 255)
    return np.stack([np.minimum(255, 2 * d), np.clip(2 * d - 255, 0, 255), np.zeros_like(d)], 2)


def edge_overlay(ref, nat):
    """Grey base (average of both), original edges green, native edges magenta (overlap = white)."""
    base = (luma(ref) + luma(nat)) / 4
    out = np.stack([base] * 3, 2)
    er, en = sobel(luma(ref)), sobel(luma(nat))
    tr, tn = np.percentile(er, 92), np.percentile(en, 92)
    mr, mn = er > tr, en > tn
    out[mr] = [40, 255, 40]
    out[mn] = [255, 40, 255]
    out[mr & mn] = [255, 255, 255]
    return out


def side_by_side(ref, nat, heat):
    sep = np.full((H, 4, 3), 255.0)
    return np.concatenate([ref, sep, nat, sep, heat], 1)


# ---- modes ---------------------------------------------------------------------------------------

def need_game_dir():
    if not os.environ.get("F99_GAME_DIR"):
        print("visual-regress: F99_GAME_DIR unset; skipping", file=sys.stderr)
        sys.exit(SKIP)


def cmd_report(a):
    need_game_dir()
    out = os.path.abspath(a.out)
    for d in ("native", "side", "edges"):
        os.makedirs(os.path.join(out, d), exist_ok=True)
    rows = []
    for s in load_manifest():
        if s.get("enhanced") and not a.only:
            continue
        if a.only and s["id"] not in a.only.split(","):
            continue
        nat_png = os.path.join(out, "native", s["id"] + ".png")
        if render(a.fifa99, s, nat_png) == "skip":
            print("no Vulkan device; skipping", file=sys.stderr)
            return SKIP
        row = {"id": s["id"], "reference": s.get("reference"), "args": " ".join(s["args"])}
        ref_png = os.path.join(a.ref_dir, s["reference"] + ".png") if s.get("reference") else None
        if ref_png and os.path.exists(ref_png):
            ref, nat = rgb(ref_png), rgb(nat_png)
            row.update(psnr=psnr(ref, nat), ssim=ssim(ref, nat), gamma=gamma_fit(ref, nat),
                       mean_ref=[round(float(v), 1) for v in ref.reshape(-1, 3).mean(0)],
                       mean_nat=[round(float(v), 1) for v in nat.reshape(-1, 3).mean(0)])
            row["framing"] = dict(zip(("scale", "dx", "dy", "ncc"), framing_fit(ref, nat)))
            row["regions"] = {k: region_stats(ref, nat, r) for k, r in s.get("regions", {}).items()}
            row["flag"] = row["ssim"] < s.get("min_ssim", 0)
            save(side_by_side(ref, nat, diff_heat(ref, nat)), os.path.join(out, "side", s["id"] + ".png"))
            save(edge_overlay(ref, nat), os.path.join(out, "edges", s["id"] + ".png"))
        elif ref_png:
            row["missing_reference"] = ref_png
        rows.append(row)
        print(f"{s['id']}: " + (f"PSNR {row['psnr']:.2f} dB SSIM {row['ssim']:.3f}" if "psnr" in row else "rendered"))
    with open(os.path.join(out, "metrics.json"), "w") as f:
        json.dump(rows, f, indent=1)
    write_reports(out, rows, a.ref_dir)
    print(f"report: {os.path.join(out, 'report.html')}")
    return 0


def fmt(v, p=2):
    return "-" if v is None else f"{v:.{p}f}"


def write_reports(out, rows, ref_dir):
    md = ["# Visual regression report", "", f"Reference dir: `{ref_dir}`. Images: `side/` (original | native | diff), "
          "`edges/` (green original, magenta native, white both).", "",
          "| scene | ref | PSNR dB | SSIM | gamma | framing scale / dx / dy (ncc) | flag |", "|---|---|---|---|---|---|---|"]
    for r in rows:
        if "psnr" in r:
            fr = r["framing"]
            md.append(f"| {r['id']} | {r['reference']} | {fmt(r['psnr'])} | {fmt(r['ssim'], 3)} | {fmt(r['gamma'])} | "
                      f"{fr['scale']:.3f} / {fr['dx']:+.0f} / {fr['dy']:+.0f} ({fr['ncc']:.2f}) | {'LOW' if r['flag'] else ''} |")
        else:
            md.append(f"| {r['id']} | {r.get('reference') or '-'} | - | - | - | {'missing reference' if r.get('missing_reference') else 'native only'} | |")
    md += ["", "## Regions", "", "| scene | region | PSNR | SSIM | MAD | mean RGB original | mean RGB native |", "|---|---|---|---|---|---|---|"]
    for r in rows:
        for k, v in r.get("regions", {}).items():
            md.append(f"| {r['id']} | {k} | {fmt(v['psnr'])} | {fmt(v['ssim'], 3)} | {v['mad']:.1f} | {v['mean_ref']} | {v['mean_nat']} |")
    with open(os.path.join(out, "report.md"), "w") as f:
        f.write("\n".join(md) + "\n")
    h = ["<!doctype html><meta charset=utf-8><title>FIFA 99 visual regression</title>",
         "<style>body{font:13px sans-serif;background:#222;color:#ddd}img{max-width:100%}td,th{padding:2px 6px}"
         "table{border-collapse:collapse}tr:nth-child(even){background:#2c2c2c}.low{color:#f66}</style>",
         "<h1>FIFA 99 visual regression</h1><p>Left: original (Wine capture), middle: native, right: |diff|x3. "
         "Edge overlay: green original, magenta native, white both.</p>"]
    for r in rows:
        h.append(f"<h2 id='{r['id']}'>{html.escape(r['id'])}</h2><p><code>{html.escape(r['args'])}</code></p>")
        if "psnr" in r:
            fr = r["framing"]
            cls = " class=low" if r["flag"] else ""
            h.append(f"<p{cls}>PSNR {fmt(r['psnr'])} dB, SSIM {fmt(r['ssim'], 3)}, gamma {fmt(r['gamma'])}, mean RGB original "
                     f"{r['mean_ref']} native {r['mean_nat']}, framing scale {fr['scale']:.3f} dx {fr['dx']:+.0f} dy {fr['dy']:+.0f} "
                     f"(ncc {fr['ncc']:.2f})</p>")
            h.append(f"<img src='side/{r['id']}.png'><br><img src='edges/{r['id']}.png' width=640>")
        else:
            h.append(f"<img src='native/{r['id']}.png' width=640>")
    with open(os.path.join(out, "report.html"), "w") as f:
        f.write("\n".join(h) + "\n")


def signature(path):
    """Exact hash of the decoded RGB pixels + 8x6 block-mean luma grid (coarse, survives driver rounding)."""
    a = rgb(path)
    sha = hashlib.sha256(np.clip(a, 0, 255).astype(np.uint8).tobytes()).hexdigest()
    grid = luma(a).reshape(6, H // 6, 8, W // 8).mean((1, 3))
    return {"sha256": sha, "grid": [round(float(v), 1) for v in grid.ravel()]}


def cmd_golden(a):
    need_game_dir()
    enhanced = a.mode == "enhanced"
    gpath = os.path.join(HERE, "enhanced.json" if enhanced else "golden.json")
    golden = {} if a.update or not os.path.exists(gpath) else json.load(open(gpath))
    tmp = os.path.join(a.out, a.mode)
    os.makedirs(tmp, exist_ok=True)
    fails, new = [], {}
    for s in load_manifest():
        if not s.get("enhanced" if enhanced else "golden"):
            continue
        png = os.path.join(tmp, s["id"] + ".png")
        if render(a.fifa99, s, png) == "skip":
            print("no Vulkan device; skipping", file=sys.stderr)
            return SKIP
        sig = new[s["id"]] = signature(png)
        if enhanced:
            # Keep the tolerant grid in common coordinates, but hash every native pixel.
            with Image.open(png) as image:
                sig["sha256"] = hashlib.sha256(image.convert("RGB").tobytes()).hexdigest()
                sig["size"] = list(image.size)
        g = golden.get(s["id"])
        if a.update:
            print(f"{s['id']}: {sig['sha256'][:16]}")
            continue
        if g is None:
            fails.append(f"{s['id']}: not in {os.path.basename(gpath)}")
            continue
        if sig.get("size") != g.get("size"):
            fails.append(f"{s['id']}: resolution changed")
            continue
        dmax = max(abs(x - y) for x, y in zip(sig["grid"], g["grid"], strict=True))
        exact = sig["sha256"] == g["sha256"]
        ok = exact or dmax <= a.tolerance
        print(f"{s['id']}: {'exact' if exact else f'grid max delta {dmax:.1f}'} -> {'ok' if ok else 'FAIL'}")
        if not ok:
            fails.append(f"{s['id']}: grid max delta {dmax:.1f} > {a.tolerance} (render: {png})")
    if a.update:
        with open(gpath, "w") as f:
            json.dump(new, f, indent=1, sort_keys=True)
            f.write("\n")
        print(f"wrote {gpath}")
        return 0
    for m in fails:
        print("FAIL " + m, file=sys.stderr)
    return 1 if fails else 0


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("mode", choices=["report", "golden", "enhanced"])
    p.add_argument("--fifa99", required=True)
    p.add_argument("--ref-dir", default=os.path.join(REPO_GENERATED, "oracle", "shots"))
    p.add_argument("--out", default=os.path.join(REPO_GENERATED, "visual"))
    p.add_argument("--only", default="")
    p.add_argument("--update", action="store_true", help="rewrite only the selected golden or enhanced signatures")
    p.add_argument("--tolerance", type=float, default=2.0, help="golden: max 8x6 block luma delta when the hash differs")
    a = p.parse_args()
    return cmd_report(a) if a.mode == "report" else cmd_golden(a)


if __name__ == "__main__":
    sys.exit(main())
