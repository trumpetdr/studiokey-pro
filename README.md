# StudioKey Pro — Zero-Touch Broadcast Auto Chroma Key + Camera Controller for OBS (macOS)

A native macOS Apple Silicon (M1/M2/M3/M4) OBS Studio plugin that **automatically controls his Logitech Brio 100 hardware AND builds a $50,000-grade broadcast key** from **one single button** — no Logi Tune, no camera menus, no digging through settings.

---

## What Happens When He Clicks ONE Button (`AUTO`)

1. **Direct USB UVC Hardware Control (No Logi Tune Needed):**
   - Connects directly to his **Logitech Brio 100** over macOS IOKit USB Video Class (UVC) — live, while OBS is running.
   - Reads his current studio lighting, then automatically **locks Exposure, White Balance, and Gain**, turns **OFF** Backlight Compensation and Low-Light FPS drop, and dials **Sharpness down to 20%** (killing the artificial black/green hair halos).
2. **Automatic Screen & Signal Analysis (`studiokey-analyzer.c`):**
   - Waits ~330ms for the locked sensor to settle, captures 1 GPU frame, isolates the green screen around him, and measures his exact screen RGB, lighting evenness, and MJPEG chroma noise floor.
   - Fits a **6-term 2D quadratic Virtual Clean Plate** across R, G, and B to mathematically flatten vignetting and uneven lighting — even while he sits in the chair.
3. **7-Stage Broadcast GPU Shader (`studiokey.effect` on Apple Silicon Metal):**
   - **Luma-Guided Bilateral Chroma Reconstruction** (fixes the Brio 100's 4:2:0/4:2:2 MJPEG stair-stepping on hair).
   - **Dual-Matte Architecture** (solid Core Matte + delicate Hair/Edge Matte).
   - **Ultimatte / Keylight Color-Difference Despill + Luminance Restoration**.
   - **Edge Halo Replacement / Defringe**.
   - **Real-Time Background Light Wrap** (pick his background source right in the same panel).
4. **All Adjustments in One Little Panel:**
   - Need to tweak **Camera Exposure, White Balance, Sharpness, or Gain**? They're live hardware sliders right inside the same StudioKey Pro panel.
   - Done streaming and hopping on a Zoom call? Click **`Unlock Camera (Restore Auto for Zoom / Calls)`** right in the same panel.

---

## 1-Step Installation on His M1 Mac

Copy the `studiokey-pro` folder onto his Mac, open **Terminal**, and run:

```bash
cd /path/to/studiokey-pro
chmod +x build-and-install-mac.sh
./build-and-install-mac.sh
```

Compiles natively for Apple Silicon in ~5 seconds and installs to:
```
~/Library/Application Support/obs-studio/plugins/studiokey-pro.plugin
```

*(Or push to GitHub to auto-build a double-click `StudioKey-Pro-macOS-AppleSilicon.pkg` installer via `.github/workflows/build-macos.yml`.)*

---

## Daily Use (Literally 1 Click)

1. In OBS, right-click the **Logitech Brio 100** source → **Filters** → **`+`** → **StudioKey Pro (Broadcast Auto Chroma Key)**.
2. Click **`AUTO (Lock Camera Hardware + Perfect Key)`** — done!
3. *(Optional extras in the same panel)*:
   - Step out of frame for 1 second and click **`Capture Clean Plate`** for true per-pixel IBK keying (saved permanently across restarts).
   - Pick his background under **Real-Time Background Light Wrap** so the background light wraps naturally around his hair and shoulders.
   - Drag any Camera or Key slider anytime if he wants to fine-tune.
