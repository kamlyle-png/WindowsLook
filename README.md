> [!IMPORTANT]
> **Disclaimer:** WindowsLook is an independent, community-built open-source project and is **not affiliated with, endorsed by, or associated with Microsoft or Windows** in any way.
>
> This software is intended strictly as a **convenience utility** for hands-free desktop unlock using a standard RGB webcam—it is **not** a certified biometric security boundary, does not replace Windows Hello hardware security (such as IR depth sensors or TPM-backed biometric isolation), and should not be relied upon for high-security or enterprise authorization.

# WindowsLook — Face Unlock for Windows 11

**WindowsLook** is a custom Windows 11 V2 Credential Provider and biometric authentication service powered by **OpenVINO** (Intel NPU with automatic CPU fallback) and **OpenCV**. It brings fast, hands-free face unlock with a top-center animated lock-screen overlay to Windows 11 laptops that lack an infrared Windows Hello camera.

---

## How the Face Unlock Mechanism Works

WindowsLook separates **Windows logon UI interaction**, **credential storage**, and **biometric inference** across three isolated components so camera access and neural inference run with minimal latency while Windows credentials stay protected under `LocalSystem` DPAPI.

### 1. System Component Overview

```mermaid
flowchart LR
    subgraph Winlogon ["Secure Desktop (winsta0\\winlogon)"]
        LogonUI["Windows LogonUI.exe"]
        CredProv["WindowsLookCredProv.dll<br/>(V2 Credential Provider)"]
        Overlay["Top-Center GDI+ Overlay<br/>(WS_EX_TOPMOST)"]
    end

    subgraph System ["LocalSystem Privilege Boundary"]
        Svc["WindowsLookService.exe<br/>(Biometric Broker)"]
        Vault[("DPAPI Vault<br/>vault.bin")]
        Profile[("DPAPI Face Template<br/>mobilefacenet-v2.dpapi")]
    end

    subgraph ML ["Biometric Worker (windowslook_ml.exe)"]
        Cam["MSMF Webcam<br/>(Main COM Thread)"]
        OV["OpenVINO NPU / CPU<br/>(Background Thread)"]
    end

    LogonUI <-->|"COM IPC"| CredProv
    CredProv <-->|"Named Pipe<br/>\\\\.\\pipe\\WindowsLookAuthPipe"| Svc
    Svc -->|"Spawns (--verify-once)"| ML
    Svc <-->|"Decrypt / 24h Window"| Vault
    Cam -->|"Cloned Frames"| OV
    Profile -->|"512-D Embeddings"| OV
    ML -->|"Live Status Hints"| Overlay
```

### 2. Lock-Screen Unlock Sequence

```mermaid
sequenceDiagram
    autonumber
    actor User
    participant LogonUI as Windows LogonUI
    participant CP as WindowsLookCredProv.dll
    participant Svc as WindowsLookService.exe
    participant ML as windowslook_ml.exe
    participant Cam as Webcam + OpenVINO

    User->>LogonUI: Wakes PC / Views Lock Screen (Win + L)
    LogonUI->>CP: Instantiate "WindowsLook ID" Tile
    CP->>Svc: Connect \\.\pipe\WindowsLookAuthPipe
    Svc->>Svc: Check disabled.flag & 24-hour window

    alt Disabled or >24h since last Fingerprint/PIN
        Svc-->>CP: DISABLED / EXPIRED
        CP-->>LogonUI: Prompt user for Fingerprint or PIN
    else Active & Within 24h Window
        Svc->>ML: Spawn in winsta0\winlogon (--verify-once)
        par Parallel Startup (~1.5s)
            ML->>ML: Show top-center animated GDI+ overlay
            ML->>Cam: Open MSMF camera on main COM thread
        and
            ML->>Cam: Compile YuNet, Anti-Spoof & MobileFaceNet on NPU/CPU
        end

        loop Up to 12 Seconds
            Cam-->>ML: Frame + YuNet face box + landmarks
            ML->>Cam: MiniFASNetV2 liveness (real >= 0.002)
            ML->>Cam: MobileFaceNet cosine similarity (score >= 0.44)
        end

        ML->>ML: 2-frame match streak -> Mint green pulse
        ML-->>Svc: Exit Code 0 (Verified)
        Svc->>Svc: Decrypt vault.bin via LocalSystem DPAPI
        Svc-->>CP: OK | Domain\User | Password (zeroed after read)
        CP-->>LogonUI: KERB_INTERACTIVE_UNLOCK_LOGON
        LogonUI-->>User: Desktop Unlocked
    end
```

---

## Quick Install (End Users)
1. Download **`WindowsLookSetup.exe`** from the [**Latest GitHub Release**](../../releases/latest).
2. Run `WindowsLookSetup.exe` and accept the Administrator prompt.
3. When **Settings - WindowsLook Face Unlock** opens:
   1. Click **Verify with Windows Hello** (Fingerprint or PIN) to unlock settings.
   2. Click **Set unlock password** to save your Windows sign-in password locally.
   3. Click **Enroll my face** and follow the 9-angle circular head-pose guide.
   4. Press **`Win + L`** to test hands-free unlock.

To uninstall completely, run `C:\Program Files\WindowsLook\Uninstall-WindowsLook.ps1` as Administrator.

---

## Building from Source

```powershell
# 1. Build Native Service & ML Worker
cmake -S native -B build -A x64 -DOpenVINO_DIR="<path-to-openvino-cmake>" -DOpenCV_DIR="<path-to-opencv-cmake>"
cmake --build build --config Release

# 2. Build Windows Credential Provider DLL
cmake -S credprov -B credprov\build -A x64
cmake --build credprov\build --config Release

# 3. Build WindowsLook Settings UI
dotnet build WindowsLook.csproj -c Release -o out
```
