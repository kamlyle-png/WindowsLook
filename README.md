# WindowsLook

**Hands-free RGB webcam face unlock for Windows 11.**

WindowsLook (formerly *Glance*) is an open-source Windows 11 V2 Credential Provider and local biometric authentication utility. Powered by OpenVINO and OpenCV, it brings fast, offline facial recognition to standard RGB webcams—no specialized infrared (IR) Windows Hello camera required.

---

## ✨ What's New in v1.1.0

* **Apple Face ID–Style 60-Tick Circular Enrollment:** Guided, EMA-smoothed head-pose tracking starting at 12 o'clock captures 9 distinct facial angles and saves them as 512-dimensional embeddings.
* **Adaptive Self-Learning Templates:** High-confidence matches continuously blend into stored slots (`0.85 * slot + 0.15 * embedding`), keeping your profile accurate across lighting changes and subtle appearance shifts.
* **Attention-Aware Gaze Check:** Optional horizontal gaze centering (`require_attention.flag`) ensures your eyes are directed at the screen before unlocking.
* **Instant Lock-Screen Retry:** Re-trigger facial scanning directly from the Windows 11 lock screen via tile click or keyboard shortcut.
* **Headless Diagnostic Mode:** Runs verification silently in the background without intrusive camera popups during normal lock-screen flows.

---

## 🏗️ Architecture

WindowsLook separates UI presentation, privileged credential storage, and machine learning inference across four isolated components:

| Component | Binary / Path | Role |
| :--- | :--- | :--- |
| **Credential Provider** | `WindowsLookCredProv.dll` | Native C++ COM V2 provider (`{3B254778-520E-464E-8D9B-950E25C95767}`) communicating with `LogonUI.exe` over a named pipe (`\\.\pipe\WindowsLookAuthPipe`). |
| **System Service** | `WindowsLookService.exe` | Runs under `LocalSystem` to manage DPAPI-encrypted vaults, enforce 24-hour verification windows, and spawn the ML worker in active user sessions. |
| **ML Worker** | `windowslook_ml.exe` | Handles webcam capture, head-pose tracking, gaze detection, and 512-D facial embedding inference via OpenVINO & OpenCV. |
| **Settings App** | `WindowsLook.exe` | .NET 8 WinForms dark-mode utility gated by Windows Hello (`UserConsentVerifier`) for managing enrollment, attention checks, and unlock toggles. |

---

## 🔒 Privacy & Security Model

* **100% Local Processing:** All camera frames, pose estimations, and neural network inferences execute locally on your CPU/GPU. Zero telemetry or biometric data ever leaves your machine.
* **Hardware- & Machine-Bound Encryption:** Biometric templates and credentials are encrypted using Windows Data Protection API (DPAPI) under `LocalSystem` inside `C:\ProgramData\WindowsLook\`.
* **24-Hour Verification Window:** Requires periodic primary authentication to maintain security hygiene alongside convenience.
* **Consent-Gated Settings:** Modifying enrollment data or security toggles requires native Windows Hello verification (`UserConsentVerifier`).

---

## 🛠️ Building from Source

### Prerequisites
* **OS:** Windows 11 (x64)
* **IDE / Compiler:** Visual Studio 2026 (v18) with Desktop Development with C++ (`x64`)
* **Build System:** CMake 3.22+
* **.NET SDK:** .NET 8.0 SDK (for the WinForms Settings UI)
* **Dependencies:** OpenVINO Runtime SDK & OpenCV SDK

### Build Steps

1. **Clone the repository:**
   ```bash
   git clone https://github.com<your-username>/WindowsLook.git
   cd WindowsLook
   ```

2. **Build Native Components (`windowslook_ml`, `WindowsLookService`, `WindowsLookCredProv.dll`):**
   ```bash
   cmake -B build -G "Visual Studio 18 2026" -A x64 -DCMAKE_PREFIX_PATH="C:/path/to/sdk"
   cmake --build build --config Release
   ```

3. **Build the Settings App (`WindowsLook.exe`):**
   ```bash
   dotnet build src/SettingsApp/WindowsLook.csproj -c Release
   ```

---

## 📦 Installation & Registration

1. Copy the compiled binaries and required OpenVINO/OpenCV runtime DLLs to `C:\Program Files\WindowsLook\`.
2. Copy `WindowsLookCredProv.dll` to `C:\Windows\System32\`.
3. Register the Credential Provider CLSID (`{3B254778-520E-464E-8D9B-950E25C95767}`) in the Windows Registry under:
   ```text
   HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\{3B254778-520E-464E-8D9B-950E25C95767}
   ```
4. Install and start `WindowsLookService.exe` as a `LocalSystem` Windows Service.
5. Launch **WindowsLook** (`WindowsLook.exe`) to complete your 60-tick circular face enrollment.

---

## ⚠️ Disclaimer

WindowsLook is an experimental, open-source convenience utility designed for standard RGB webcams. Because standard RGB cameras lack hardware depth-sensing and infrared liveness detection, WindowsLook does not provide the same anti-spoofing guarantees as certified Windows Hello IR hardware. Use alongside a strong Windows PIN or password.

---

## 📄 License

Distributed under the MIT License. See `LICENSE` for more information.
