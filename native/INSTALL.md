# Native Bridge Installation, Verification & Removal

> Only needed for **live Cubase Pro 15.0.30.287 control**. Offline workflows (schema inspection, SMF tools, synth preset file editing, and unit tests) do not require installing the native bridge.

Because `CodexMultiBridge.dll` loads inside Cubase from Steinberg's system-wide Shared Components directory, installation affects that directory for the host on this PC. Inspect the source, build locally via [native/README.md](README.md), and install only on a test machine you control. `native/install.ps1` never downloads files, edits Cubase preferences, kills processes, or self-elevates.

---

## 1. Preflight Check (Standard User Account)

Run from the repository root under the **normal Windows account** that runs Cubase and your MCP client:

```powershell
$box = Join-Path $env:LOCALAPPDATA 'Cubase MCP\cubase-internals'
New-Item -ItemType Directory -Path $box -Force | Out-Null
.\native\install.ps1 -Action Check
```

Pass `-BuildDir <path>` if you used a custom `--out` directory, and `-CubaseExe <path>` if `Cubase15.exe` is outside the default Steinberg folder.

### Interpreting `Check` Output
- `TargetFree = True`: No existing `CodexMultiBridge.dll` or install receipt is present. Record `Build` and `DllSha256`.
- `AlreadyPresent = True` or `ReceiptPresent = True`: Existing files detected—the script will **not** overwrite or adopt unmanaged files.
  - `OwnedAndUnchanged = True` confirms the installed DLL matches this script's previous install receipt (`InstalledBuild`, `InstalledBuildMatches`, and `InstalledBytesMatch`).
- If the target directory is missing, the Cubase binary fingerprint mismatches, or an unrecognized DLL is present, **stop** and do not force-replace existing components.

### Upgrading Between Versions

| Version | Native `build_id` |
| --- | --- |
| `v1.3.1` | `580fc50bdfcf5aca` |
| `v1.3.0` | `186d9d44222d88f8` |
| `v1.2.0` | `689a4d1f3a9c95d3` |

Before upgrading, keep a backup of your previous `native/build` directory and MCP client config. Confirm the existing installation is owned by `install.ps1`, run **Step 3 (Uninstall)**, then run **Step 2 (Install)** with the new build. Reconnect your MCP client after updating the Python package.

---

## 2. Explicit Install (Elevated 64-Bit PowerShell)

1. Save all work and **exit Cubase and Nuendo cleanly**.
2. Open a **64-bit Administrator PowerShell**, change to the repository root, confirm `-Action Check` matches your standard-user check, and run:

```powershell
.\native\install.ps1 -Action Check
.\native\install.ps1 -Action Install
```

The script places exactly two files in `%CommonProgramFiles%\Steinberg\Shared Components`:
- `CodexMultiBridge.dll`
- `CodexMultiBridge.private-install.json` (ownership marker, `build_id`, and DLL SHA-256)

### Smoke-Test Connectivity

Switch back to your **normal user account**, launch Cubase (staying at the Hub is fine), and run:

```powershell
.\.venv\Scripts\python.exe scripts\connection.py --host
```

Confirm:
- `"connected": true`
- `"build_id"` matches your `Check` output / `native/build/build.json`
- `"pending_receipts": 0`

If Cubase fails to start, shows a crash recovery dialog, or reports a `build_id` mismatch, close Cubase cleanly and run **Step 3 (Uninstall)**. Once verified, proceed to a disposable test project using [docs/TESTING.md](../docs/TESTING.md).

---

## 3. Clean Removal (Uninstall)

Disconnect your MCP client and exit Cubase/Nuendo cleanly. From an **elevated 64-bit PowerShell** at the repository root (original build directory not required; works even after a Cubase update):

```powershell
.\native\install.ps1 -Action Uninstall
```

When the filename, install receipt, and DLL SHA-256 all match, the script disables both files in place by appending a shared random `.disabled` suffix (files are never silently deleted, and user mailbox data, templates, projects, and optional extensions are untouched). If the installed DLL was modified externally or only a receipt remains, inspect the file origin manually before making changes.
