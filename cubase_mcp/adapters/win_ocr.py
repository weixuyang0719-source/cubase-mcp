"""Read text from an in-process window capture with Windows' built-in OCR (Windows.Media.Ocr, zh-Hans).

Steinberg-drawn dialog bodies are not standard controls, so their message text is only readable from pixels.
Used only to CONFIRM a dialog's identity before a narrow, whitelisted answer; any failure means "not confirmed".
"""

from __future__ import annotations

from pathlib import Path
import os
import re
import subprocess
import tempfile

def windows_powershell() -> str:
    """Use only the system executable. Respect local script execution policy."""
    system = Path(os.environ.get("SystemRoot", ""))
    if not system.is_absolute():
        raise OSError("Windows system folder unavailable")
    return str(system / "System32/WindowsPowerShell/v1.0/powershell.exe")


_SCRIPT = r"""
param([string]$Path, [string]$Lang, [string]$Region = "")
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Runtime.WindowsRuntime
$null = [Windows.Storage.StorageFile, Windows.Storage, ContentType = WindowsRuntime]
$null = [Windows.Media.Ocr.OcrEngine, Windows.Foundation, ContentType = WindowsRuntime]
$null = [Windows.Graphics.Imaging.BitmapDecoder, Windows.Graphics, ContentType = WindowsRuntime]
$null = [Windows.Globalization.Language, Windows.Globalization, ContentType = WindowsRuntime]
$asTask = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
function Await($op, [Type]$t) { $task = $asTask.MakeGenericMethod($t).Invoke($null, @($op)); $task.Wait(-1) | Out-Null; $task.Result }
$engine = [Windows.Media.Ocr.OcrEngine]::TryCreateFromLanguage((New-Object Windows.Globalization.Language $Lang))
if (-not $engine) { exit 3 }
$file = Await ([Windows.Storage.StorageFile]::GetFileFromPathAsync($Path)) ([Windows.Storage.StorageFile])
$stream = Await ($file.OpenAsync([Windows.Storage.FileAccessMode]::Read)) ([Windows.Storage.Streams.IRandomAccessStream])
$decoder = Await ([Windows.Graphics.Imaging.BitmapDecoder]::CreateAsync($stream)) ([Windows.Graphics.Imaging.BitmapDecoder])
if ($Region) {
  # Deploy 31: OCR one region (fractions x0,y0,x1,y1 of the image), scaled x3 for small UI text.
  $f = $Region.Split(",") | ForEach-Object { [double]::Parse($_, [Globalization.CultureInfo]::InvariantCulture) }
  $w = [uint32]$decoder.PixelWidth * 3; $h = [uint32]$decoder.PixelHeight * 3
  $t = New-Object Windows.Graphics.Imaging.BitmapTransform
  $t.ScaledWidth = $w; $t.ScaledHeight = $h
  $t.InterpolationMode = [Windows.Graphics.Imaging.BitmapInterpolationMode]::Fant
  $b = New-Object Windows.Graphics.Imaging.BitmapBounds
  $b.X = [uint32]($f[0] * $w); $b.Y = [uint32]($f[1] * $h)
  $b.Width = [uint32](($f[2] - $f[0]) * $w); $b.Height = [uint32](($f[3] - $f[1]) * $h)
  $t.Bounds = $b
  $bitmap = Await ($decoder.GetSoftwareBitmapAsync([Windows.Graphics.Imaging.BitmapPixelFormat]::Bgra8, [Windows.Graphics.Imaging.BitmapAlphaMode]::Premultiplied, $t, [Windows.Graphics.Imaging.ExifOrientationMode]::IgnoreExifOrientation, [Windows.Graphics.Imaging.ColorManagementMode]::DoNotColorManage)) ([Windows.Graphics.Imaging.SoftwareBitmap])
} else {
  $bitmap = Await ($decoder.GetSoftwareBitmapAsync()) ([Windows.Graphics.Imaging.SoftwareBitmap])
}
$result = Await ($engine.RecognizeAsync($bitmap)) ([Windows.Media.Ocr.OcrResult])
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
foreach ($line in $result.Lines) { Write-Output $line.Text }
"""


def ocr_image(path: Path, lang: str = "zh-Hans-CN", timeout: float = 30.0,
              region: tuple[float, float, float, float] | None = None) -> str | None:
    """OCR lines of an image file (BMP/PNG/JPG), or None when OCR is unavailable or failed.

    region: (x0, y0, x1, y1) fractions of the image to read (scaled x3 first), e.g. a plug-in's preset-name field."""
    if region is not None:
        x0, y0, x1, y1 = (float(v) for v in region)
        if not (0.0 <= x0 < x1 <= 1.0 and 0.0 <= y0 < y1 <= 1.0):
            raise ValueError("region must be fractions x0 < x1, y0 < y1 within 0..1")
    with tempfile.TemporaryDirectory(prefix="cubase-mcp-ocr-") as tmp:
        script = Path(tmp) / "ocr.ps1"
        script.write_text(_SCRIPT, encoding="utf-8-sig")
        try:
            run = subprocess.run([windows_powershell(), "-NoProfile", "-NonInteractive",
                                  "-File", str(script), "-Path", str(Path(path).resolve()), "-Lang", lang]
                                 + (["-Region", ",".join(f"{v:.4f}" for v in region)] if region is not None else []),
                                 capture_output=True, timeout=timeout)
        except (OSError, subprocess.TimeoutExpired):
            return None
    if run.returncode != 0:
        return None
    return run.stdout.decode("utf-8", "replace")


def compact(text: str) -> str:
    """OCR-tolerant comparison form: casefold, no whitespace or quotes, dash-like marks as '-'."""
    text = re.sub(r"\s+", "", text or "").casefold()
    text = re.sub(r"[_‐-―−]", "-", text)
    return re.sub(r"[\"'‘’“”《》「」『』`]", "", text)
