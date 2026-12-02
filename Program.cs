using System.Diagnostics;
using Microsoft.Win32;
using Windows.Security.Credentials.UI;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

namespace WindowsLook;
static class Program {
    [STAThread] static void Main() { using var instance = new System.Threading.Mutex(true, "Local\\WindowsLookDesktopDiagnostic-v04", out bool first); if(!first) { MessageBox.Show("WindowsLook is already running. Open it from the notification area."); return; } ApplicationConfiguration.Initialize(); Application.Run(new MainForm()); }
}

sealed class MainForm : Form {
    readonly Label state = new() { AutoSize = true, ForeColor = Color.White, Font = new Font("Segoe UI", 15) };
    readonly TextBox log = new() { Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical, Dock = DockStyle.Fill, BackColor = Color.FromArgb(26,28,34), ForeColor = Color.White, BorderStyle = BorderStyle.None };
    readonly CheckBox auto = new() { Text = "Run a face test after waking and signing in", AutoSize = true, ForeColor = Color.Gainsboro };
    readonly CheckBox cpuOnly = new() { Text = "Use CPU instead of NPU", AutoSize = true, ForeColor = Color.Gainsboro };
    readonly NumericUpDown camera = new() { Minimum = 0, Maximum = 8, Value = 0, Width = 60 };
    readonly System.Windows.Forms.Timer timer = new() { Interval = 1000 };
    readonly Button verify = new() { Text = "Verify with Windows Hello", AutoSize = true };
    readonly Button enroll = new() { Text = "Enroll my face", AutoSize = true };
    readonly Button test = new() { Text = "Run face diagnostic", AutoSize = true };
    readonly Button clear = new() { Text = "Delete face profile", AutoSize = true };
    readonly Button revoke = new() { Text = "Revoke verification", AutoSize = true }; readonly Button setPwd = new() { Text = "Set unlock password", AutoSize = true }; readonly Button toggleFaceId = new() { Text = "Disable Face Unlock", AutoSize = true };
        readonly Icon appIcon = Icon.ExtractAssociatedIcon(Application.ExecutablePath) ?? SystemIcons.Application;
    readonly NotifyIcon tray = new() { Icon = SystemIcons.Application, Text = "WindowsLook desktop diagnostics", Visible = true };
    readonly ContextMenuStrip trayMenu = new();
    readonly ToolStripMenuItem trayVerify = new("Verify with Windows Hello"), trayEnroll = new("Enroll face profile"), trayTest = new("Run face diagnostic"), trayCancel = new("Cancel diagnostic");
    readonly CheckBox pillEnabled = new() { Text = "Show floating scan status", Checked = true, AutoSize = true, ForeColor = Color.Gainsboro }; readonly CheckBox requireAttention = new() { Text = "Require attention (looking at screen)", Checked = File.Exists(@"C:\ProgramData\WindowsLook\require_attention.flag"), AutoSize = true, ForeColor = Color.Gainsboro };
    readonly StatusPill pill = new();
    readonly System.Windows.Forms.Timer resultHold = new() { Interval=900 };
    bool resultVisible;
    readonly ToolTip hints = new() { AutoPopDelay=20000, InitialDelay=400, ReshowDelay=120, ShowAlways=true };
    bool exiting, enrollmentActive, diagnosticActive;
    DateTimeOffset? verifiedUtc; long verifiedTick; int failures; int generation;
    bool locked, wakePending, verifying, suspended; Process? scanner;
    string Root => AppContext.BaseDirectory;
    string Profile => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "WindowsLook", "mobilefacenet-v2.dpapi");
    bool HasEnrolledProfile => File.Exists(Profile) || File.Exists(@"C:\ProgramData\WindowsLook\mobilefacenet-v2.dpapi"); bool Valid => verifiedUtc is DateTimeOffset t && DateTimeOffset.UtcNow >= t && DateTimeOffset.UtcNow - t < TimeSpan.FromHours(24) && Environment.TickCount64 >= verifiedTick && Environment.TickCount64 - verifiedTick < 86400000;
    public MainForm() {
        Text = "Settings — WindowsLook Face Unlock";
        Icon = appIcon;
        tray.Icon = appIcon;
        AutoScaleMode = AutoScaleMode.Font;
        Font = new Font("Segoe UI", 9f);
        ClientSize = new Size(860, 610);
        FormBorderStyle = FormBorderStyle.FixedSingle;
        MaximizeBox = false;
        BackColor = Color.FromArgb(32, 32, 32); // Windows 11 Dark Settings (#202020)
        ForeColor = Color.White;

        // GDI+ anti-aliased rounded rectangle helper
        Func<Rectangle, int, System.Drawing.Drawing2D.GraphicsPath> roundPath = (rect, r) => {
            var path = new System.Drawing.Drawing2D.GraphicsPath();
            int d = r * 2;
            path.AddArc(rect.X, rect.Y, d, d, 180, 90);
            path.AddArc(rect.Right - d, rect.Y, d, d, 270, 90);
            path.AddArc(rect.Right - d, rect.Bottom - d, d, d, 0, 90);
            path.AddArc(rect.X, rect.Bottom - d, d, d, 90, 90);
            path.CloseFigure();
            return path;
        };

        Action<Control, int, Color> applyRounded = (ctrl, radius, borderColor) => {
            Action updateRegion = () => {
                if (ctrl.Width <= radius * 2 || ctrl.Height <= radius * 2) return;
                using var p = roundPath(new Rectangle(0, 0, ctrl.Width, ctrl.Height), radius);
                ctrl.Region?.Dispose();
                ctrl.Region = new Region(p);
            };
            ctrl.Resize += (_, _) => { updateRegion(); ctrl.Invalidate(); };
            ctrl.Paint += (_, e) => {
                if (ctrl.Width <= radius * 2 || ctrl.Height <= radius * 2) return;
                e.Graphics.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
                using var p = roundPath(new Rectangle(0, 0, ctrl.Width - 1, ctrl.Height - 1), radius);
                using var pen = new Pen(borderColor, 1f);
                e.Graphics.DrawPath(pen, p);
            };
            updateRegion();
        };

        // Root layout: compact header + 4 cards + stretch Activity Log + bottom status bar
        var rootLayout = new TableLayoutPanel { Dock = DockStyle.Fill,
            Padding = new Padding(20, 12, 20, 10),
            ColumnCount = 1,
            RowCount = 7
        };
        rootLayout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        for (int i = 0; i < 5; i++) rootLayout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        rootLayout.RowStyles.Add(new RowStyle(SizeType.Percent, 100)); // Activity log
        rootLayout.RowStyles.Add(new RowStyle(SizeType.AutoSize));     // Bottom footer

        // Header
        var headerPanel = new FlowLayoutPanel {
            FlowDirection = FlowDirection.TopDown,
            WrapContents = false,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = new Padding(0, 0, 0, 8)
        };
        var breadcrumb = new Label {
            Text = "Accounts  ›  Sign-in options  ›  WindowsLook Face Unlock",
            UseMnemonic = false,
            AutoSize = true,
            Font = new Font("Segoe UI", 8.5f),
            ForeColor = Color.FromArgb(165, 165, 165),
            Margin = new Padding(0, 0, 0, 1)
        };
        var pageTitle = new Label {
            Text = "WindowsLook Face Unlock",
            UseMnemonic = false,
            AutoSize = true,
            Font = new Font("Segoe UI Semibold", 15.5f),
            ForeColor = Color.White,
            Margin = new Padding(0)
        };
        headerPanel.Controls.Add(breadcrumb);
        headerPanel.Controls.Add(pageTitle);
        rootLayout.Controls.Add(headerPanel, 0, 0);

        Func<TableLayoutPanel> makeCardTable = () => {
            var t = new TableLayoutPanel {
                Dock = DockStyle.Fill,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                BackColor = Color.FromArgb(43, 43, 43),
                Padding = new Padding(14, 7, 14, 7),
                Margin = new Padding(0, 0, 0, 6),
                ColumnCount = 2,
                RowCount = 1
            };
            t.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            t.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            t.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            applyRounded(t, 8, Color.FromArgb(62, 62, 62));
            return t;
        };

        Func<string, string, FlowLayoutPanel> makeTextStack = (heading, desc) => {
            var stack = new FlowLayoutPanel {
                FlowDirection = FlowDirection.TopDown,
                WrapContents = false,
                AutoSize = true,
                Anchor = AnchorStyles.Left,
                Margin = new Padding(0, 0, 12, 0)
            };
            var lblH = new Label {
                Text = heading,
                UseMnemonic = false,
                AutoSize = true,
                Font = new Font("Segoe UI Semibold", 9.5f),
                ForeColor = Color.White,
                Margin = new Padding(0, 0, 0, 2)
            };
            var lblD = new Label {
                Text = desc,
                UseMnemonic = false,
                AutoSize = true,
                Font = new Font("Segoe UI", 8.25f),
                ForeColor = Color.FromArgb(185, 185, 185),
                Margin = new Padding(0)
            };
            stack.Controls.Add(lblH);
            stack.Controls.Add(lblD);
            return stack;
        };

        // CARD 1: Identity Verification
        var cardVerify = makeCardTable();
        cardVerify.Controls.Add(makeTextStack(
            "1. Verify your identity to unlock WindowsLook settings",
            "Verify with Fingerprint or PIN first, then save your password & enroll your face (press Win + L to test)."
        ), 0, 0);
        verify.AutoSize = true;
        verify.MinimumSize = new Size(195, 34);
        verify.Padding = new Padding(14, 6, 14, 6);
        verify.Anchor = AnchorStyles.Right;
        verify.FlatStyle = FlatStyle.Flat;
        verify.FlatAppearance.BorderSize = 0;
        verify.Font = new Font("Segoe UI Semibold", 9.25f);
        verify.BackColor = Color.FromArgb(96, 205, 255);
        verify.ForeColor = Color.FromArgb(0, 24, 36);
        applyRounded(verify, 6, Color.FromArgb(96, 205, 255));
        verify.EnabledChanged += (_, _) => {
            verify.BackColor = verify.Enabled ? Color.FromArgb(96, 205, 255) : Color.FromArgb(55, 55, 55);
            verify.ForeColor = verify.Enabled ? Color.FromArgb(0, 24, 36) : Color.FromArgb(120, 120, 120);
        };
        cardVerify.Controls.Add(verify, 1, 0);
        rootLayout.Controls.Add(cardVerify, 0, 1);

        // CARD 2: Primary Setup (Password + Face Enrollment)
        var cardSetup = makeCardTable();
        cardSetup.Controls.Add(makeTextStack(
            "2. Account credentials & face profile",
            "Save your Windows password for lock-screen sign-in and capture your 9-angle face template."
        ), 0, 0);
        var setupBtns = new FlowLayoutPanel { AutoSize = true, WrapContents = false, Anchor = AnchorStyles.Right, Margin = new Padding(0) };
        foreach (var b in new[] { setPwd, enroll }) {
            b.AutoSize = true;
            b.MinimumSize = new Size(138, 32);
            b.Padding = new Padding(12, 5, 12, 5);
            b.Margin = new Padding(6, 0, 0, 0);
            b.FlatStyle = FlatStyle.Flat;
            b.FlatAppearance.BorderSize = 0;
            b.Font = new Font("Segoe UI Semibold", 8.75f);
            b.Enabled = false;
            b.BackColor = Color.FromArgb(52, 52, 52);
            b.ForeColor = Color.FromArgb(115, 115, 115);
            applyRounded(b, 6, Color.FromArgb(75, 75, 75));
            b.EnabledChanged += (_, _) => {
                b.BackColor = b.Enabled ? Color.FromArgb(62, 62, 62) : Color.FromArgb(52, 52, 52);
                b.ForeColor = b.Enabled ? Color.White : Color.FromArgb(115, 115, 115);
            };
            setupBtns.Controls.Add(b);
        }
        cardSetup.Controls.Add(setupBtns, 1, 0);
        rootLayout.Controls.Add(cardSetup, 0, 2);

        // CARD 3: Lock-Screen Face Unlock Enable / Disable Toggle
        var cardToggle = makeCardTable();
        cardToggle.Controls.Add(makeTextStack(
            "Face unlock on Windows lock screen",
            "Pause or resume automatic camera unlock when your PC is locked (preserves saved face & password)."
        ), 0, 0);
        toggleFaceId.AutoSize = true;
        toggleFaceId.MinimumSize = new Size(155, 32);
        toggleFaceId.Padding = new Padding(12, 5, 12, 5);
        toggleFaceId.Anchor = AnchorStyles.Right;
        toggleFaceId.FlatStyle = FlatStyle.Flat;
        toggleFaceId.FlatAppearance.BorderSize = 0;
        toggleFaceId.Font = new Font("Segoe UI Semibold", 8.75f);
        toggleFaceId.Enabled = false;
        toggleFaceId.BackColor = Color.FromArgb(52, 52, 52);
        toggleFaceId.ForeColor = Color.FromArgb(115, 115, 115);
        applyRounded(toggleFaceId, 6, Color.FromArgb(75, 75, 75));
        toggleFaceId.EnabledChanged += (_, _) => {
            toggleFaceId.BackColor = toggleFaceId.Enabled ? Color.FromArgb(62, 62, 62) : Color.FromArgb(52, 52, 52);
            toggleFaceId.ForeColor = toggleFaceId.Enabled ? Color.White : Color.FromArgb(115, 115, 115);
        };
        cardToggle.Controls.Add(toggleFaceId, 1, 0);
        rootLayout.Controls.Add(cardToggle, 0, 3);

// CARD 4: Camera, Inference Options & Auxiliary Tools
var cardOpts = new TableLayoutPanel {
Dock = DockStyle.Top,
AutoSize = true,
AutoSizeMode = AutoSizeMode.GrowAndShrink,
BackColor = Color.FromArgb(43, 43, 43),
Padding = new Padding(14, 7, 14, 5),
Margin = new Padding(0, 0, 0, 7),
ColumnCount = 1,
RowCount = 2
};
cardOpts.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
cardOpts.RowStyles.Add(new RowStyle(SizeType.AutoSize));
cardOpts.RowStyles.Add(new RowStyle(SizeType.AutoSize));
applyRounded(cardOpts, 8, Color.FromArgb(62, 62, 62));
var optsRow1 = new FlowLayoutPanel { AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, WrapContents = false, Dock = DockStyle.Top, Margin = new Padding(0, 0, 0, 4) };
cpuOnly.AutoSize = true; cpuOnly.UseMnemonic = false; cpuOnly.ForeColor = Color.FromArgb(230, 230, 230); cpuOnly.Font = new Font("Segoe UI", 8.75f); cpuOnly.Margin = new Padding(0, 3, 14, 0);
pillEnabled.AutoSize = true; pillEnabled.UseMnemonic = false; pillEnabled.ForeColor = Color.FromArgb(230, 230, 230); pillEnabled.Font = new Font("Segoe UI", 8.75f); pillEnabled.Margin = new Padding(0, 3, 14, 0); requireAttention.AutoSize = true; requireAttention.UseMnemonic = false; requireAttention.ForeColor = Color.FromArgb(230, 230, 230); requireAttention.Font = new Font("Segoe UI", 8.75f); requireAttention.Margin = new Padding(0, 3, 14, 0);
var cameraLabel = new Label {
Text = "Camera Index (0 = Built-in, 1+ = USB):",
UseMnemonic = false,
AutoSize = true,
Font = new Font("Segoe UI", 8.75f),
ForeColor = Color.FromArgb(230, 230, 230),
Margin = new Padding(0, 4, 6, 0)
};
camera.Width = 56;
camera.BackColor = Color.FromArgb(55, 55, 55);
camera.ForeColor = Color.White;
camera.Margin = new Padding(0, 1, 0, 0);
optsRow1.Controls.AddRange(new Control[] { cpuOnly, pillEnabled, requireAttention, cameraLabel, camera });
var optsRow2 = new FlowLayoutPanel { AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, WrapContents = false, Dock = DockStyle.Top, Margin = new Padding(0) };
foreach (var b in new[] { test, clear, revoke }) {
b.AutoSize = true;
b.MinimumSize = new Size(125, 29);
b.Padding = new Padding(10, 4, 10, 4);
b.Margin = new Padding(0, 0, 8, 0);
b.FlatStyle = FlatStyle.Flat;
b.FlatAppearance.BorderSize = 0;
b.Font = new Font("Segoe UI", 8.5f);
b.Enabled = false;
b.BackColor = Color.FromArgb(52, 52, 52);
b.ForeColor = Color.FromArgb(115, 115, 115);
applyRounded(b, 6, Color.FromArgb(75, 75, 75));
b.EnabledChanged += (_, _) => {
b.BackColor = b.Enabled ? Color.FromArgb(62, 62, 62) : Color.FromArgb(52, 52, 52);
b.ForeColor = b.Enabled ? Color.White : Color.FromArgb(115, 115, 115);
};
optsRow2.Controls.Add(b);
}
cardOpts.Controls.Add(optsRow1, 0, 0);
cardOpts.Controls.Add(optsRow2, 0, 1);
rootLayout.Controls.Add(cardOpts, 0, 4);
// CARD 5: Activity Log (stretches cleanly with remaining height)
var cardLog = new TableLayoutPanel {
Dock = DockStyle.Fill,
BackColor = Color.FromArgb(43, 43, 43),
Padding = new Padding(12, 8, 12, 10),
Margin = new Padding(0, 0, 0, 6),
ColumnCount = 1,
RowCount = 2
};
cardLog.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
cardLog.RowStyles.Add(new RowStyle(SizeType.AutoSize));
cardLog.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
applyRounded(cardLog, 8, Color.FromArgb(62, 62, 62));
var lblLogHeader = new Label {
Text = "Activity log",
UseMnemonic = false,
AutoSize = true,
Font = new Font("Segoe UI Semibold", 8.75f),
ForeColor = Color.FromArgb(205, 205, 205),
Margin = new Padding(0, 0, 0, 4)
};
var logFrame = new Panel {
Dock = DockStyle.Fill,
BackColor = Color.FromArgb(28, 28, 28),
Padding = new Padding(8, 6, 8, 6),
Margin = new Padding(0)
};
applyRounded(logFrame, 6, Color.FromArgb(55, 55, 55));
log.Dock = DockStyle.Fill;
log.BackColor = Color.FromArgb(28, 28, 28);
log.ForeColor = Color.FromArgb(230, 230, 230);
log.Font = new Font("Consolas", 8.75f);
log.BorderStyle = BorderStyle.None;
logFrame.Controls.Add(log);
cardLog.Controls.Add(lblLogHeader, 0, 0);
cardLog.Controls.Add(logFrame, 0, 1);
rootLayout.Controls.Add(cardLog, 0, 5);
// Bottom Small Footer Status
state.Dock = DockStyle.Fill;
state.AutoSize = true;
state.UseMnemonic = false;
state.Font = new Font("Segoe UI", 8.5f);
state.ForeColor = Color.FromArgb(160, 160, 160);
state.Margin = new Padding(0);
rootLayout.Controls.Add(state, 0, 6);
Controls.Add(rootLayout);
        Shown += (_, _) => {
            var screenArea = Screen.FromControl(this).WorkingArea;
            int targetW = Math.Min(Math.Max(920, rootLayout.GetPreferredSize(Size.Empty).Width + 16), screenArea.Width - 32);
            int targetH = Math.Min(rootLayout.GetPreferredSize(new Size(targetW, 0)).Height + 90, screenArea.Height - 40);
            ClientSize = new Size(targetW, targetH);
            MinimumSize = new Size(Math.Min(780, targetW), Math.Min(520, targetH));
            CenterToScreen();
        };
hints.SetToolTip(cameraLabel, "0 selects the default built-in webcam. Use 1 or higher for external USB cameras.");
hints.SetToolTip(camera, "0 = Built-in webcam, 1+ = External USB camera.");
hints.SetToolTip(cpuOnly, "Run recognition and liveness on CPU instead of Intel NPU.");
hints.SetToolTip(pillEnabled, "Show the floating scan status pill during desktop diagnostics.");
hints.SetToolTip(verify, "Verify with Windows Hello (Fingerprint or PIN) to unlock settings.");
hints.SetToolTip(enroll, "Capture a 9-pose face profile for lock-screen sign-in.");
hints.SetToolTip(toggleFaceId, "Temporarily disable or re-enable lock-screen Face Unlock.");
hints.SetToolTip(test, "Run a local face recognition diagnostic.");
hints.SetToolTip(clear, "Delete your saved face profile and password.");
hints.SetToolTip(revoke, "End the current 24-hour verification window.");const string disabledFlag = @"C:\ProgramData\WindowsLook\disabled.flag";
        Action syncToggleText = () => {
            bool isDisabled = File.Exists(disabledFlag);
            toggleFaceId.Text = isDisabled ? "Enable Face Unlock" : "Disable Face Unlock";
        };
        syncToggleText();
        toggleFaceId.Click += (_,_) => {
            if (!Valid || locked || suspended) return;
            bool isDisabled = File.Exists(disabledFlag);
            string action = isDisabled ? "enable" : "disable";
            string detail = isDisabled
                ? "Enable WindowsLook Face Unlock on the Windows lock screen?"
                : "Disable WindowsLook Face Unlock on the Windows lock screen?\r\n\r\nYour enrolled face profile and password will be kept so you can re-enable anytime.";
            if (MessageBox.Show(this, detail, $"Confirm {action} Face Unlock", MessageBoxButtons.YesNo, MessageBoxIcon.Question) == DialogResult.Yes) {
                try {
                    Directory.CreateDirectory(@"C:\ProgramData\WindowsLook");
                    const string cpRegPath = @"SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\{3B254778-520E-464E-8D9B-950E25C95767}";
                    if (isDisabled) {
                        File.Delete(disabledFlag);
                        using var key = Microsoft.Win32.Registry.LocalMachine.CreateSubKey(cpRegPath, true);
                        key?.SetValue("", "WindowsLook Face Unlock");
                    } else {
                        File.WriteAllText(disabledFlag, "disabled");
                        Microsoft.Win32.Registry.LocalMachine.DeleteSubKeyTree(cpRegPath, false);
                    }
                    syncToggleText();
                    Write(isDisabled ? "Lock-screen Face Unlock ENABLED and restored to Windows Sign-in options." : "Lock-screen Face Unlock DISABLED and removed from Windows Sign-in options.");
                    RefreshState();
                } catch (Exception ex) {
                    Write("Toggle failed: " + ex.Message);
                }
            }
        };
        verify.Click += async (_,_) => await VerifyAsync(); enroll.Click += async (_,_) => { Write("Launching SYSTEM lock-screen face enrollment..."); bool sysOk = await WindowsLookVaultClient.EnrollSystemFaceAsync(); Write(sysOk ? "SYSTEM lock-screen face profile saved." : "SYSTEM face enrollment cancelled or failed (ensure WindowsLook runs as Admin)."); RefreshState(); }; test.Click += async (_,_) => {
    if (!Valid || locked || suspended || verifying || diagnosticActive) return;
    diagnosticActive = true;
    ClearResult();
    RefreshState();
    if (pillEnabled.Checked) {
        pill.SetStatus("Face diagnostic", "Looking for your face\nLocal recognition");
        pill.BeginPreviewScan();
        pill.Show();
    }
    Write("Launching SYSTEM face diagnostic...");
    bool matchOk = false;
    try {
        matchOk = await WindowsLookVaultClient.MatchSystemFaceAsync();
    } finally {
        diagnosticActive = false;
        if (!IsDisposed && !Disposing && !exiting) {
            if (Valid && !locked && !suspended) DisplayResult(matchOk, false);
            RefreshState();
        }
    }
    Write(matchOk ? "Face diagnostic completed (match verified)." : "Face diagnostic ended without match or was cancelled.");
};
        setPwd.Click += (_,_) => {
            if (WindowsLookVaultClient.ShowPasswordDialog(this, out var err)) {
                // Verified via Windows Hello before setting password
                Write("SYSTEM lock-screen password saved and 24-hour window activated.");
                RefreshState();
            } else if (!string.IsNullOrEmpty(err)) {
                Write(err);
                MessageBox.Show(this, err, "WindowsLook", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
        };
        revoke.Click += (_,_) => {
            try { WindowsLookVaultClient.ClearAll(); } catch { }
            Invalidate("Verification and lock-screen vault revoked.");
        };
                clear.Click += (_,_) => { if(scanner != null || locked || suspended || verifying) return; if(MessageBox.Show(this,"Delete the encrypted face profile?","WindowsLook",MessageBoxButtons.YesNo) == DialogResult.Yes) { try { if (File.Exists(Profile)) File.Delete(Profile); try { WindowsLookVaultClient.ClearAll(); } catch { } Invalidate("Local & SYSTEM face profiles deleted."); } catch(Exception ex) { Write(ex.Message); } } };
        var open = new ToolStripMenuItem("Open WindowsLook"); open.Click += (_,_) => OpenSettings();
        trayVerify.Click += async (_,_) => { OpenSettings(); await VerifyAsync(); };
        trayEnroll.Click += async (_,_) => await ScanAsync(true);
        trayTest.Click += async (_,_) => {
    Write("Launching SYSTEM face diagnostic...");
    bool matchOk = await WindowsLookVaultClient.MatchSystemFaceAsync();
    Write(matchOk ? "Face diagnostic completed (match verified)." : "Face diagnostic ended without match or was cancelled.");
};
        trayCancel.Click += (_,_) => { generation++; StopScanner(); Write("Diagnostic cancelled."); RefreshState(); };
        var exit = new ToolStripMenuItem("Exit WindowsLook"); exit.Click += (_,_) => { exiting=true; Close(); };
        trayMenu.Items.AddRange(new ToolStripItem[]{open,new ToolStripSeparator(),trayVerify,trayEnroll,trayTest,trayCancel,new ToolStripSeparator(),exit});
        tray.ContextMenuStrip=trayMenu; tray.DoubleClick += (_,_) => OpenSettings();
        pillEnabled.CheckedChanged += (_,_) => { if(!pillEnabled.Checked) ClearResult(); RefreshState(); }; requireAttention.CheckedChanged += (_,_) => { try { Directory.CreateDirectory(@"C:\ProgramData\WindowsLook"); string flag = @"C:\ProgramData\WindowsLook\require_attention.flag"; if (requireAttention.Checked) File.WriteAllText(flag, "1"); else if (File.Exists(flag)) File.Delete(flag); Write(requireAttention.Checked ? "Require attention ENABLED (must look at screen to unlock)." : "Require attention DISABLED."); } catch (Exception ex) { Write("Attention toggle error: " + ex.Message); } };
        resultHold.Tick += (_,_) => { ClearResult(); RefreshState(); };
        Resize += (_,_) => { if(WindowState==FormWindowState.Minimized) Hide(); };
        timer.Tick += (_,_) => { if(verifiedUtc.HasValue && !Valid) Invalidate("Daily verification expired."); else RefreshState(); };
        VisibleChanged += (_,_) => { if(!IsDisposed && !Disposing) UpdateRefreshTimer(); };
        SystemEvents.SessionSwitch += SessionSwitch; SystemEvents.PowerModeChanged += PowerChanged;
        Write("Ready. Verify first, then enroll your own face. Camera is off while locked or suspended."); RefreshState();
    }
    void OpenSettings() { if(locked || suspended) return; Show(); WindowState=FormWindowState.Normal; Activate(); }
    void Write(string text) { log.AppendText($"[{DateTime.Now:HH:mm:ss}] {text}\r\n"); }
    // Active diagnostics retain the one-second expiry check. Idle UI updates
    // are coalesced, and the timer also wakes at the earliest authorization expiry.
    void UpdateRefreshTimer() {
        if(IsDisposed || Disposing || exiting) return;
        if(scanner==null && !verifying && !diagnosticActive && !Visible && !verifiedUtc.HasValue) { timer.Stop(); return; }
        int interval=scanner!=null || verifying || diagnosticActive ? 1000 : Visible ? 10000 : 60000;
        if(verifiedUtc is DateTimeOffset t) {
            double wall=(t.AddHours(24)-DateTimeOffset.UtcNow).TotalMilliseconds;
            double monotonic=86400000d-(Environment.TickCount64-verifiedTick);
            interval=(int)Math.Clamp(Math.Ceiling(Math.Min(interval,Math.Min(wall,monotonic))),1,interval);
        }
        if(timer.Interval!=interval) timer.Interval=interval;
        if(!timer.Enabled) timer.Start();
    }
    void RefreshState() {
        bool faceDisabled = File.Exists(@"C:\ProgramData\WindowsLook\disabled.flag"); string next = locked || suspended ? "Session unavailable" : Valid ? $"{(faceDisabled ? "Face Unlock: DISABLED" : "Face Unlock: ENABLED")}  •  Hello verified ({Math.Max(0,24-(DateTimeOffset.UtcNow-verifiedUtc!.Value).TotalHours):F1} hrs remaining)" : $"{(faceDisabled ? "Face Unlock: DISABLED" : "Face Unlock: ENABLED")}  •  Windows Hello required";
        if(state.Text!=next) state.Text=next;
        bool idle = !locked && !suspended && scanner == null && !verifying && !diagnosticActive;
        verify.Enabled = idle; setPwd.Enabled = idle && Valid; toggleFaceId.Enabled = idle && Valid; enroll.Enabled = idle && Valid; test.Enabled = idle && Valid; clear.Enabled = idle && Valid; camera.Enabled = idle && Valid; cpuOnly.Enabled = idle && Valid; pillEnabled.Enabled = idle && Valid; requireAttention.Enabled = idle && Valid; revoke.Enabled = !locked && !suspended && Valid;
        trayVerify.Enabled=verify.Enabled; trayEnroll.Enabled=enroll.Enabled; trayTest.Enabled=test.Enabled; trayCancel.Enabled=scanner!=null && !locked && !suspended;
        if(!locked && !suspended && pillEnabled.Checked && (scanner!=null || diagnosticActive)) {
            pill.SetStatus(enrollmentActive ? "Face enrollment" : "Face diagnostic", enrollmentActive ? "Follow the pose guide\nHold still to capture" : "Looking for your face\nLocal recognition");
            if(!pill.Visible) { pill.BeginPreviewScan(); pill.Show(); }
        } else if(resultVisible && !locked && !suspended && Valid && pillEnabled.Checked && !verifying) {
            if(!pill.Visible) pill.Show();
        } else { ClearResult(); if(pill.Visible) pill.Hide(); }
        UpdateRefreshTimer();
    }
    void ClearResult() { resultHold.Stop(); resultVisible=false; if(scanner==null && !diagnosticActive) { pill.Hide(); pill.ResetPreviewMotion(); } }
    void DisplayResult(bool completed,bool enrollment) {
        if(!pillEnabled.Checked || locked || suspended || !Valid || exiting) return;
        resultVisible=true;
        pill.SetStatus(completed ? (enrollment?"Profile saved":"Diagnostic complete") : "Diagnostic incomplete",
            completed ? (enrollment?"Enrollment finished\nLocal profile only":"Scores in WindowsLook\nNot authentication") : "Try again\nSee diagnostic log");
        pill.ShowPreviewResult(completed?0:1);
        if(!pill.Visible) pill.Show();
        resultHold.Stop(); resultHold.Start();
    }
    void StopScanner() { try { if(scanner is { HasExited:false }) scanner.Kill(true); } catch(Exception ex) { Write("Camera process stop: " + ex.Message); } }
    void Invalidate(string why) { generation++; verifiedUtc = null; failures = 0; StopScanner(); Write(why); RefreshState(); }
    void OnUi(Action action) { if(!IsDisposed && IsHandleCreated) try { BeginInvoke(action); } catch(InvalidOperationException) {} }
    void SessionSwitch(object sender, SessionSwitchEventArgs e) => OnUi(() => {
        Write("Session event: " + e.Reason);
        switch(e.Reason) {
            case SessionSwitchReason.SessionLock: case SessionSwitchReason.ConsoleDisconnect: case SessionSwitchReason.RemoteDisconnect: locked=true; generation++; StopScanner(); break;
            case SessionSwitchReason.SessionLogoff: locked=true; Invalidate("Sign-out invalidated verification."); break;
            case SessionSwitchReason.SessionUnlock:
                locked=false;
                Write($"Normal Windows unlock observed. Wake pending={wakePending}; auto diagnostic={auto.Checked}; WindowsLook verification valid={Valid}.");
                if(wakePending && auto.Checked && Valid && File.Exists(Profile) && !suspended && scanner==null && !verifying) _=ScanAsync(false);
                wakePending=false; break;
        } RefreshState();
    });
    void PowerChanged(object sender, PowerModeChangedEventArgs e) => OnUi(() => {
        Write("Power event: " + e.Mode);
        if(e.Mode==PowerModes.Suspend) { suspended=true; generation++; StopScanner(); }
        if(e.Mode==PowerModes.Resume) { suspended=false; wakePending=true; Write("Wake detected. Camera test is allowed only after normal Windows unlock or manual test in the desktop."); }
        RefreshState();
    });
    [System.Runtime.InteropServices.DllImport("user32.dll")]
    static extern bool SetForegroundWindow(IntPtr hWnd);
    [System.Runtime.InteropServices.DllImport("user32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
    static extern IntPtr FindWindowW(string? lpClassName, string? lpWindowName);

    async Task VerifyAsync() {
        if(locked || suspended || scanner!=null || verifying || diagnosticActive) return;
        ClearResult(); pill.Hide(); verifying=true; int epoch=generation; RefreshState();
        try {
            Activate();
            SetForegroundWindow(Handle);
            _ = System.Threading.Tasks.Task.Run(async () => {
                for (int i = 0; i < 15 && verifying; i++) {
                    await System.Threading.Tasks.Task.Delay(60);
                    IntPtr hHello = FindWindowW("Credential Dialog Xaml Host", null);
                    if (hHello != IntPtr.Zero) { SetForegroundWindow(hHello); break; }
                }
            });
            var result=await UserConsentVerifierInterop.RequestVerificationForWindowAsync(Handle,"Verify your identity for the WindowsLook recognition test.");
            if(result==UserConsentVerificationResult.Verified && epoch==generation && !locked && !suspended) { verifiedUtc=DateTimeOffset.UtcNow; verifiedTick=Environment.TickCount64; failures=0; Write("Windows Hello verification succeeded. This authorizes only WindowsLook tests."); }
            else Write("Verification not renewed: "+result);
        } catch(Exception ex) { Write("Hello error: "+ex.Message); }
        finally { verifying=false; RefreshState(); }
    }
    async Task ScanAsync(bool enrollment) {
        if(!Valid || locked || suspended || scanner!=null || verifying || (!enrollment && !HasEnrolledProfile)) return;
        var psi = new ProcessStartInfo { FileName=Path.Combine(Root,"windowslook_ml.exe"), UseShellExecute=false, RedirectStandardOutput=true, RedirectStandardError=true, CreateNoWindow=true, WorkingDirectory=Root };
        psi.ArgumentList.Add(enrollment?"enroll":"match"); psi.ArgumentList.Add("--camera"); psi.ArgumentList.Add(camera.Value.ToString(System.Globalization.CultureInfo.InvariantCulture));
        if(cpuOnly.Checked) psi.ArgumentList.Add("--cpu");
        ClearResult();
        int epoch=generation; Process? p=null; bool? completed=null;
        try {
            p=Process.Start(psi) ?? throw new InvalidOperationException("Cannot launch scanner."); scanner=p; enrollmentActive=enrollment; RefreshState();
            Write(enrollment?"Enrollment: center your face and follow the ring; poses capture automatically. Escape cancels.":"Face diagnostic: look at the camera. Scores are not authentication decisions.");
            var stdout=p.StandardOutput.ReadToEndAsync(); var stderr=p.StandardError.ReadToEndAsync(); await p.WaitForExitAsync();
            var output=await stdout; var errors=await stderr;
            if(epoch!=generation || locked || suspended || !Valid) { Write("Scan discarded: authorization or session changed."); return; }
            foreach(var line in output.Split('\n',StringSplitOptions.RemoveEmptyEntries)) Write(line.Trim());
            if(!string.IsNullOrWhiteSpace(errors)) Write(errors.Trim());
            completed=p.ExitCode==0;
            if(!enrollment && p.ExitCode!=0 && ++failures>=3) Invalidate("Three incomplete diagnostics. Verify again.");
        } catch(Exception ex) { Write("Scanner error: "+ex.Message); completed=false; }
        finally {
            scanner=null; p?.Dispose();
            if(!IsDisposed && !Disposing && !exiting) {
                if(epoch==generation && completed.HasValue && !locked && !suspended && Valid) DisplayResult(completed.Value,enrollment);
                RefreshState();
            }
        }
    }
    protected override void OnFormClosing(FormClosingEventArgs e) {
        if(!exiting && e.CloseReason==CloseReason.UserClosing) { e.Cancel=true; Hide(); return; }
        SystemEvents.SessionSwitch-=SessionSwitch; SystemEvents.PowerModeChanged-=PowerChanged;
        timer.Stop(); StopScanner(); tray.Visible=false; tray.Dispose(); if(!ReferenceEquals(appIcon,SystemIcons.Application)) appIcon.Dispose(); trayMenu.Dispose(); resultHold.Dispose(); pill.Dispose(); hints.Dispose(); timer.Dispose(); base.OnFormClosing(e);
    }
}

// Desktop-only, click-through, non-activating overlay. No credential or sign-in integration.
sealed class StatusPill : Form {
    readonly System.Windows.Forms.Timer animation = new() { Interval=16 };
        enum PreviewMotion { None, Scan, Success, Failure, Expired }
    PreviewMotion previewMotion;
    float resultPulse;
    readonly Stopwatch motionClock = new(), shapeClock = new();
    const int CanvasWidth=108, CanvasHeight=108;
    const float ShapeDuration=180f;
    const float SuccessDuration=250f, FailureDuration=420f;
    public void BeginPreviewScan() => SetPreviewMotion(PreviewMotion.Scan);
    public void ShowPreviewResult(int scenario) => SetPreviewMotion(scenario switch {
        0 => PreviewMotion.Success, 1 => PreviewMotion.Failure, _ => PreviewMotion.Expired
    });
    void SetPreviewMotion(PreviewMotion next) {
        resultPulse=previewMotion==PreviewMotion.Scan ? ScanPulse((float)motionClock.Elapsed.TotalMilliseconds) : 0f;
        if(next==PreviewMotion.Scan) shapeClock.Restart();
        else if(previewMotion==PreviewMotion.None) shapeClock.Reset();
        previewMotion=next; motionClock.Restart(); animation.Interval=16;
        if(Visible) { RenderOverlay(); animation.Start(); }
    }
    public void ResetPreviewMotion() {
        previewMotion=PreviewMotion.None; motionClock.Reset(); shapeClock.Reset(); animation.Stop();
        if(Visible) RenderOverlay();
    }
    public StatusPill() {
        FormBorderStyle=FormBorderStyle.None; ShowInTaskbar=false; TopMost=true;
        AutoScaleMode=AutoScaleMode.None; StartPosition=FormStartPosition.Manual;
        ClientSize=new Size(CanvasWidth,CanvasHeight);
        animation.Tick += (_,_)=>{
            if(!Visible || IsDisposed || Disposing) { animation.Stop(); return; }
            RenderOverlay();
            bool shaping=shapeClock.IsRunning && shapeClock.ElapsedMilliseconds<ShapeDuration;
            if(previewMotion!=PreviewMotion.Scan && !shaping && (previewMotion==PreviewMotion.Expired || (previewMotion==PreviewMotion.Success && motionClock.Elapsed.TotalMilliseconds>=SuccessDuration) || (previewMotion==PreviewMotion.Failure && motionClock.Elapsed.TotalMilliseconds>=FailureDuration) || previewMotion==PreviewMotion.None)) animation.Stop();
        };
    }
    protected override bool ShowWithoutActivation => true;
    protected override CreateParams CreateParams { get { var p=base.CreateParams; p.ExStyle |= 0x08000000 | 0x00000080 | 0x00080000 | 0x00000020; return p; } }
    public void SetStatus(string h,string d) { AccessibleName=h; AccessibleDescription=d; }
    void PlaceOnScreen(Rectangle area) {
        float dpi=DeviceDpi/96f;
        float scale=Math.Min(dpi,Math.Min(Math.Max(1,area.Width-16)/(float)CanvasWidth,Math.Max(1,area.Height-16)/(float)CanvasHeight));
        ClientSize=new Size(Math.Max(1,(int)Math.Round(CanvasWidth*scale)),Math.Max(1,(int)Math.Round(CanvasHeight*scale)));
        Location=new Point(area.Left+(area.Width-Width)/2,area.Top+(int)Math.Round(12*dpi));
    }
    protected override void OnVisibleChanged(EventArgs e) {
        base.OnVisibleChanged(e); if(IsDisposed || Disposing) return;
        if(Visible) { PlaceOnScreen(Screen.FromPoint(Cursor.Position).WorkingArea); RenderOverlay(); if(previewMotion!=PreviewMotion.None) animation.Start(); } else animation.Stop();
    }
    protected override void OnDpiChanged(DpiChangedEventArgs e) {
        base.OnDpiChanged(e); if(Visible) { PlaceOnScreen(Screen.FromRectangle(e.SuggestedRectangle).WorkingArea); RenderOverlay(); }
    }
    static float Ease(float t) { t=Math.Clamp(t,0f,1f); return t*t*t*(t*(6f*t-15f)+10f); }
    static PointF Mix(PointF a,PointF b,float t) => new(a.X+(b.X-a.X)*t,a.Y+(b.Y-a.Y)*t);
    // Shared icon-inspired vector renderer for both live diagnostics and simulation.
    // The normalized geometry follows the approved blue app icon, including its rounded brackets.
    static GraphicsPath IconTile(RectangleF r,float radius) {
        var path=new GraphicsPath(); float d=Math.Min(radius*2,Math.Min(r.Width,r.Height));
        path.AddArc(r.Left,r.Top,d,d,180,90); path.AddArc(r.Right-d,r.Top,d,d,270,90);
        path.AddArc(r.Right-d,r.Bottom-d,d,d,0,90); path.AddArc(r.Left,r.Bottom-d,d,d,90,90); path.CloseFigure(); return path;
    }
    // Rounded scan brackets follow the same corner radius as the enclosing black shape.
    // The normalized inset and radius keep the scan glyph visually concentric.
    static void Brackets(Graphics g,Pen pen) {
        const float left=11.5f,top=11.5f,right=36.5f,bottom=36.5f,r=6.5f;
        const float tail=3.5f;
        using var p=new GraphicsPath();
        p.AddLine(left,top+r+tail,left,top+r);
        p.AddArc(left,top,r*2,r*2,180,90);
        p.AddLine(left+r,top,left+r+tail,top);
        p.StartFigure();
        p.AddLine(right-r-tail,top,right-r,top);
        p.AddArc(right-r*2,top,r*2,r*2,270,90);
        p.AddLine(right,top+r,right,top+r+tail);
        p.StartFigure();
        p.AddLine(right,bottom-r-tail,right,bottom-r);
        p.AddArc(right-r*2,bottom-r*2,r*2,r*2,0,90);
        p.AddLine(right-r,bottom,right-r-tail,bottom);
        p.StartFigure();
        p.AddLine(left+r+tail,bottom,left+r,bottom);
        p.AddArc(left,bottom-r*2,r*2,r*2,90,90);
        p.AddLine(left,bottom-r,left,bottom-r-tail);
        g.DrawPath(pen,p);
    }
    static float ScanPulse(float ms) => (1f-(float)Math.Cos(ms*2*Math.PI/1050f))*.5f;
    void DrawThemedGlyph(Graphics g,RectangleF bounds) {
        float ms=(float)motionClock.Elapsed.TotalMilliseconds;
        float progress=previewMotion==PreviewMotion.Success ? Ease(ms/SuccessDuration) : 0f;
        float shake=0;
        if(previewMotion==PreviewMotion.Failure) {
            float t=Math.Clamp(ms/FailureDuration,0f,1f);
            // Smooth onset and decay, with no sudden stop or position jump.
            float envelope=(float)Math.Sin(Math.PI*t)*(1f-t);
            shake=4.4f*(float)Math.Sin(t*Math.PI*6)*envelope;
        }
        float pulse=previewMotion==PreviewMotion.Scan ? ScanPulse(ms) : resultPulse*(1-Ease(ms/160f));
        Color cyan=Color.FromArgb(170+(int)(26*pulse),232+(int)(14*pulse),255);
        var saved=g.Save();
        try {
            g.TranslateTransform(bounds.X,bounds.Y); g.ScaleTransform(bounds.Width/48f,bounds.Height/48f);
            g.TranslateTransform(shake,0);
            // Flat, soft cyan strokes; no blue tile, outline, shadow, or perimeter ring.
            DrawFace(g,progress,cyan);
        } finally { g.Restore(saved); }
    }
    void DrawFace(Graphics g,float progress,Color cyan) {
        if(previewMotion==PreviewMotion.Expired) {
            using var lockPen=new Pen(cyan,2.15f){StartCap=LineCap.Round,EndCap=LineCap.Round,LineJoin=LineJoin.Round};
            g.DrawArc(lockPen,17,13,14,16,180,180);
            using var body=IconTile(new RectangleF(15,21,18,13),3.5f); g.DrawPath(lockPen,body); g.DrawLine(lockPen,24,26,24,29); return;
        }
        // The frame and eyes gently collapse inward as the smile becomes the check.
        // Retire the old features before the final check settles, rather than crossfade two icons.
        float retire=Ease(progress/.74f);
        int alpha=(int)Math.Round(255*(1-retire));
        if(alpha>0) {
            var saved=g.Save();
            try {
                float shrink=1f-.16f*progress;
                g.TranslateTransform(24,24); g.ScaleTransform(shrink,shrink); g.TranslateTransform(-24,-24);
                using var face=new Pen(Color.FromArgb(alpha,cyan),2.15f){StartCap=LineCap.Round,EndCap=LineCap.Round,LineJoin=LineJoin.Round};
                Brackets(g,face);
                using var eye=new Pen(Color.FromArgb(alpha,cyan),2.35f){StartCap=LineCap.Round,EndCap=LineCap.Round,LineJoin=LineJoin.Round};
                g.DrawLine(eye,19.5f,20.5f,19.5f,22.5f); g.DrawLine(eye,28.5f,20.5f,28.5f,22.5f);
            } finally { g.Restore(saved); }
        }
        // Two smooth cubic segments continuously turn the curved smile into a checkmark.
        var a=Mix(new PointF(19,28),new PointF(15,23),progress);
        var mid=Mix(new PointF(24,30.7f),new PointF(21.5f,30),progress);
        var d=Mix(new PointF(29,28),new PointF(33,17),progress);
        using var mouth=new Pen(cyan,2.15f+.25f*progress){StartCap=LineCap.Round,EndCap=LineCap.Round,LineJoin=LineJoin.Round};
        if(progress>=1f) { g.DrawLines(mouth,new[]{a,mid,d}); return; }
        using var curve=new GraphicsPath();
        curve.AddBezier(a,Mix(new PointF(20.4f,29.8f),new PointF(17.17f,25.33f),progress),Mix(new PointF(22.3f,30.7f),new PointF(19.33f,27.67f),progress),mid);
        curve.AddBezier(mid,Mix(new PointF(25.7f,30.7f),new PointF(25.33f,25.67f),progress),Mix(new PointF(27.6f,29.8f),new PointF(29.17f,21.33f),progress),d);
        g.DrawPath(mouth,curve);
    }
    void DrawOverlay(Graphics g) {
        g.Clear(Color.Transparent); if(previewMotion==PreviewMotion.None) return;
        g.SmoothingMode=SmoothingMode.AntiAlias; g.PixelOffsetMode=PixelOffsetMode.HighQuality;
        float scale=Math.Min(ClientSize.Width/(float)CanvasWidth,ClientSize.Height/(float)CanvasHeight);
        g.TranslateTransform((ClientSize.Width-CanvasWidth*scale)/2f,(ClientSize.Height-CanvasHeight*scale)/2f); g.ScaleTransform(scale,scale);
        float t=shapeClock.IsRunning ? Ease((float)shapeClock.Elapsed.TotalMilliseconds/ShapeDuration) : 1f;
        // Centered, glyph-only from the first visible frame. No wide pill or text is rendered.
        float side=84f+12f*t;
        float cx=CanvasWidth/2f, cy=50f;
        var frame=new RectangleF(cx-side/2f,cy-side/2f,side,side);
        using var outline=IconTile(frame,side*(34f/96f));
        g.FillPath(Brushes.Black,outline);
        float glyph=side*(104f/96f);
        DrawThemedGlyph(g,new RectangleF(cx-glyph/2f,cy-glyph/2f,glyph,glyph));
    }
    // Per-pixel alpha: opaque black inside the shape, transparent outside its antialiased edges.
    // A top-down 32-bit DIB is rendered as premultiplied alpha, then published as a layered window.
    [StructLayout(LayoutKind.Sequential)] struct NativePoint { public int X,Y; public NativePoint(int x,int y){X=x;Y=y;} }
    [StructLayout(LayoutKind.Sequential)] struct NativeSize { public int W,H; public NativeSize(int w,int h){W=w;H=h;} }
    [StructLayout(LayoutKind.Sequential,Pack=1)] struct Blend { public byte Operation,Flags,Opacity,Format; }
    [StructLayout(LayoutKind.Sequential)] struct BitmapHeader {
        public uint Size; public int Width,Height; public ushort Planes,BitCount; public uint Compression,SizeImage; public int XPelsPerMeter,YPelsPerMeter; public uint ClrUsed,ClrImportant;
    }
    [DllImport("gdi32.dll")] static extern IntPtr CreateCompatibleDC(IntPtr dc);
    [DllImport("gdi32.dll")] static extern IntPtr CreateDIBSection(IntPtr dc,ref BitmapHeader info,uint usage,out IntPtr bits,IntPtr section,uint offset);
    [DllImport("gdi32.dll")] static extern IntPtr SelectObject(IntPtr dc,IntPtr obj);
    [DllImport("gdi32.dll")] [return:MarshalAs(UnmanagedType.Bool)] static extern bool DeleteObject(IntPtr obj);
    [DllImport("gdi32.dll")] [return:MarshalAs(UnmanagedType.Bool)] static extern bool DeleteDC(IntPtr dc);
    [DllImport("user32.dll",SetLastError=true)] [return:MarshalAs(UnmanagedType.Bool)] static extern bool UpdateLayeredWindow(IntPtr window,IntPtr target,ref NativePoint destination,ref NativeSize size,IntPtr source,ref NativePoint origin,uint colorKey,ref Blend blend,uint flags);
    void RenderOverlay() {
        if(!Visible || IsDisposed || Disposing || !IsHandleCreated || ClientSize.Width<2 || ClientSize.Height<2) return;
        int w=ClientSize.Width,h=ClientSize.Height;
        IntPtr dc=IntPtr.Zero,dib=IntPtr.Zero,previous=IntPtr.Zero;
        try {
            dc=CreateCompatibleDC(IntPtr.Zero); if(dc==IntPtr.Zero) return;
            var header=new BitmapHeader{Size=(uint)Marshal.SizeOf<BitmapHeader>(),Width=w,Height=-h,Planes=1,BitCount=32};
            dib=CreateDIBSection(dc,ref header,0,out IntPtr bits,IntPtr.Zero,0); if(dib==IntPtr.Zero || bits==IntPtr.Zero) return;
            using(var bitmap=new Bitmap(w,h,w*4,PixelFormat.Format32bppPArgb,bits)) using(var g=Graphics.FromImage(bitmap)) { DrawOverlay(g); g.Flush(); }
            previous=SelectObject(dc,dib); if(previous==IntPtr.Zero || previous==new IntPtr(-1)) { previous=IntPtr.Zero; return; }
            var dst=new NativePoint(Left,Top); var size=new NativeSize(w,h); var origin=new NativePoint(0,0); var blend=new Blend{Opacity=255,Format=1};
            if(!UpdateLayeredWindow(Handle,IntPtr.Zero,ref dst,ref size,dc,ref origin,0,ref blend,2)) {
                Debug.WriteLine("WindowsLook overlay render failed: "+Marshal.GetLastWin32Error()); animation.Stop();
            }
        } finally { if(previous!=IntPtr.Zero) SelectObject(dc,previous); if(dib!=IntPtr.Zero) DeleteObject(dib); if(dc!=IntPtr.Zero) DeleteDC(dc); }
    }
    // All visible pixels are supplied by the layered surface; do not paint an opaque Form background.
    protected override void OnPaintBackground(PaintEventArgs e) { }
    protected override void OnPaint(PaintEventArgs e) { }
    protected override void Dispose(bool disposing) { if(disposing) animation.Dispose(); base.Dispose(disposing); }
}


// Clearly labeled desktop simulation. Does not contact Winlogon or collect credentials.
sealed class WakePreview : Form {
    readonly ComboBox scenario = new() { DropDownStyle=ComboBoxStyle.DropDownList, Dock=DockStyle.Top };
    readonly Label result = new() { Dock=DockStyle.Fill, TextAlign=ContentAlignment.MiddleCenter, ForeColor=Color.White, Font=new Font("Segoe UI",12) };
    readonly Button run = new() { Text="Run simulation", Dock=DockStyle.Bottom, Height=40 };
    readonly StatusPill demo = new();
    readonly System.Windows.Forms.Timer tick = new() { Interval=900 };
    bool showingResult;
    public WakePreview(Icon icon) {
        Text="WindowsLook | Desktop simulation only"; Icon=icon; StartPosition=FormStartPosition.CenterParent;
        Size=new Size(520,300); MinimumSize=new Size(440,260); BackColor=Color.FromArgb(17,19,23);
        var panel=new Panel { Dock=DockStyle.Fill, Padding=new Padding(18) };
        var banner=new Label { Dock=DockStyle.Top, Height=48, Text="PREVIEW ONLY ??? not Windows sign-in\r\nNo camera or password is used.", ForeColor=Color.LightSkyBlue, Font=new Font("Segoe UI",10,FontStyle.Bold) };
        scenario.Items.AddRange(new object[]{"Simulated face match", "Simulated face not recognized", "Simulated daily verification expired"}); scenario.SelectedIndex=0;
        result.Text="Choose a scenario and run the preview.";
        run.Click += (_,_)=>Begin();
        tick.Tick += (_,_)=>{ if(showingResult) End(); else ShowResult(); };
        panel.Controls.Add(result); panel.Controls.Add(run); panel.Controls.Add(scenario); panel.Controls.Add(banner); Controls.Add(panel);
    }
    void Begin() {
        tick.Stop(); showingResult=false; run.Enabled=false; scenario.Enabled=false;
        if(scenario.SelectedIndex==2) { ShowResult(); return; }
        result.Text="Simulated scan in progress...";
        demo.SetStatus("Face scan preview","Looking for your face\nSimulation only");
        demo.BeginPreviewScan(); demo.Show(); tick.Interval=900; tick.Start();
    }
    void ShowResult() {
        tick.Stop(); showingResult=true;
        int selected=scenario.SelectedIndex;
        demo.SetStatus(selected switch {0=>"Face recognized",1=>"Face not recognized",_=>"Verification expired"},selected switch {
            0=>"Simulated success\nWindows unchanged",1=>"Simulated failure\nUse normal sign-in",_=>"Windows Hello required\nSimulation only"
        });
        demo.ShowPreviewResult(selected); if(!demo.Visible) demo.Show();
        result.Text=selected switch {
            0=>"Simulated match complete.\r\nWindows access remains unchanged.",
            1=>"Simulated match unsuccessful.\r\nUse your normal Windows sign-in method.",
            _=>"Simulated authorization expired.\r\nDaily Windows Hello verification would be required."
        };
        tick.Interval=selected==1?950:850; tick.Start();
    }
    void End() {
        tick.Stop(); demo.Hide(); demo.ResetPreviewMotion(); showingResult=false; scenario.Enabled=true; run.Enabled=true;
    }
    protected override void OnFormClosing(FormClosingEventArgs e) { tick.Stop(); demo.Hide(); base.OnFormClosing(e); }
    protected override void Dispose(bool disposing) { if(disposing) { tick.Dispose(); demo.Dispose(); } base.Dispose(disposing); }
}


static class WindowsLookVaultClient
{
    static string SendCommand(string command, int timeoutMs = 3000)
    {
        using var pipe = new System.IO.Pipes.NamedPipeClientStream(".", "WindowsLookEnrollPipe", System.IO.Pipes.PipeDirection.InOut);
        pipe.Connect(timeoutMs);
        var outBytes = System.Text.Encoding.Unicode.GetBytes(command);
        pipe.Write(outBytes, 0, outBytes.Length);
        pipe.Flush();

        var inBuf = System.Buffers.ArrayPool<byte>.Shared.Rent(256);
        try
        {
            int read = pipe.Read(inBuf, 0, 256);
            return System.Text.Encoding.Unicode.GetString(inBuf, 0, read);
        }
        finally
        {
            System.Buffers.ArrayPool<byte>.Shared.Return(inBuf);
        }
    }

    public static bool EnrollCredentials(string domain, string username, string password)
    {
        string dom = string.IsNullOrWhiteSpace(domain) ? "." : domain.Trim();
        string reply = SendCommand($"ENROLL|{dom}|{username.Trim()}|{password}");
        return reply.StartsWith("SAVED", StringComparison.Ordinal);
    }

    public static System.Threading.Tasks.Task<bool> EnrollSystemFaceAsync() =>
    System.Threading.Tasks.Task.Run(() => SendCommand("ENROLL_FACE", 185000).StartsWith("FACE_SAVED", StringComparison.Ordinal));

public static System.Threading.Tasks.Task<bool> MatchSystemFaceAsync() =>
    System.Threading.Tasks.Task.Run(() => SendCommand("MATCH_FACE", 25000).StartsWith("MATCH_OK", StringComparison.Ordinal));

    public static bool ClearAll() =>
        SendCommand("CLEAR_ALL").StartsWith("CLEARED", StringComparison.Ordinal);

    public static bool ShowPasswordDialog(IWin32Window owner, out string error)
    {
        error = string.Empty;

        Func<Rectangle, int, System.Drawing.Drawing2D.GraphicsPath> roundPath = (rect, r) => {
            var path = new System.Drawing.Drawing2D.GraphicsPath();
            int d = r * 2;
            path.AddArc(rect.X, rect.Y, d, d, 180, 90);
            path.AddArc(rect.Right - d, rect.Y, d, d, 270, 90);
            path.AddArc(rect.Right - d, rect.Bottom - d, d, d, 0, 90);
            path.AddArc(rect.X, rect.Bottom - d, d, d, 90, 90);
            path.CloseFigure();
            return path;
        };

        Action<Control, int, Color> applyRounded = (ctrl, radius, borderColor) => {
            Action updateRegion = () => {
                if (ctrl.Width <= radius * 2 || ctrl.Height <= radius * 2) return;
                using var p = roundPath(new Rectangle(0, 0, ctrl.Width, ctrl.Height), radius);
                ctrl.Region?.Dispose();
                ctrl.Region = new Region(p);
            };
            ctrl.Resize += (_, _) => { updateRegion(); ctrl.Invalidate(); };
            ctrl.Paint += (_, e) => {
                if (ctrl.Width <= radius * 2 || ctrl.Height <= radius * 2) return;
                e.Graphics.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
                using var p = roundPath(new Rectangle(0, 0, ctrl.Width - 1, ctrl.Height - 1), radius);
                using var pen = new Pen(borderColor, 1f);
                e.Graphics.DrawPath(pen, p);
            };
            updateRegion();
        };

        using var dlg = new Form
        {
            Text = "WindowsLook - Lock-Screen Password",
            AutoScaleMode = AutoScaleMode.Font,
            Font = new Font("Segoe UI", 9.25f),
            FormBorderStyle = FormBorderStyle.FixedDialog,
            MaximizeBox = false,
            MinimizeBox = false,
            StartPosition = FormStartPosition.CenterParent,
            BackColor = Color.FromArgb(32, 32, 32),
            ForeColor = Color.White,
            Padding = new Padding(18)
        };

        var root = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 1,
            RowCount = 3,
            Margin = new Padding(0),
            Padding = new Padding(0)
        };
        root.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        root.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        root.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        root.RowStyles.Add(new RowStyle(SizeType.AutoSize));

        var lblTitle = new Label
        {
            Text = "Lock-screen sign-in credentials",
            UseMnemonic = false,
            AutoSize = true,
            Font = new Font("Segoe UI Semibold", 11.5f),
            ForeColor = Color.White,
            Margin = new Padding(0, 0, 0, 10)
        };
        root.Controls.Add(lblTitle, 0, 0);

        // Rounded card container matching Windows 11 Settings
        var card = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            BackColor = Color.FromArgb(43, 43, 43),
            Padding = new Padding(16, 14, 16, 16),
            Margin = new Padding(0, 0, 0, 14),
            ColumnCount = 1,
            RowCount = 3
        };
        card.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        card.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        card.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        card.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        applyRounded(card, 8, Color.FromArgb(62, 62, 62));

        var lblUser = new Label
        {
            Text = $"Windows Account: {Environment.UserDomainName}\\{Environment.UserName}",
            UseMnemonic = false,
            AutoSize = true,
            Font = new Font("Segoe UI Semibold", 9.25f),
            ForeColor = Color.FromArgb(96, 205, 255),
            Margin = new Padding(0, 0, 0, 6)
        };
        var lblPwd = new Label
        {
            Text = "Enter your Windows account password (encrypted locally under SYSTEM):",
            UseMnemonic = false,
            AutoSize = true,
            Font = new Font("Segoe UI", 8.75f),
            ForeColor = Color.FromArgb(195, 195, 195),
            Margin = new Padding(0, 0, 0, 8)
        };

        var inputHost = new Panel
        {
            Dock = DockStyle.Fill,
            Height = 34,
            BackColor = Color.FromArgb(28, 28, 28),
            Padding = new Padding(10, 6, 10, 6),
            Margin = new Padding(0)
        };
        applyRounded(inputHost, 6, Color.FromArgb(78, 78, 78));

        var txtPwd = new TextBox
        {
            Dock = DockStyle.Fill,
            UseSystemPasswordChar = true,
            BackColor = Color.FromArgb(28, 28, 28),
            ForeColor = Color.White,
            Font = new Font("Segoe UI", 9.5f),
            BorderStyle = BorderStyle.None
        };
        inputHost.Controls.Add(txtPwd);

        card.Controls.Add(lblUser, 0, 0);
        card.Controls.Add(lblPwd, 0, 1);
        card.Controls.Add(inputHost, 0, 2);
        root.Controls.Add(card, 0, 1);

        // Action buttons row
        var btnRow = new FlowLayoutPanel
        {
            FlowDirection = FlowDirection.RightToLeft,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            Dock = DockStyle.Fill,
            WrapContents = false,
            Margin = new Padding(0)
        };

        var btnSave = new Button
        {
            Text = "Save password",
            AutoSize = true,
            MinimumSize = new Size(135, 34),
            Padding = new Padding(14, 6, 14, 6),
            Margin = new Padding(8, 0, 0, 0),
            FlatStyle = FlatStyle.Flat,
            Font = new Font("Segoe UI Semibold", 9f),
            BackColor = Color.FromArgb(96, 205, 255),
            ForeColor = Color.FromArgb(0, 24, 36),
            DialogResult = DialogResult.OK
        };
        btnSave.FlatAppearance.BorderSize = 0;
        applyRounded(btnSave, 6, Color.FromArgb(96, 205, 255));

        var btnCancel = new Button
        {
            Text = "Cancel",
            AutoSize = true,
            MinimumSize = new Size(92, 34),
            Padding = new Padding(12, 6, 12, 6),
            Margin = new Padding(0),
            FlatStyle = FlatStyle.Flat,
            Font = new Font("Segoe UI", 9f),
            BackColor = Color.FromArgb(58, 58, 58),
            ForeColor = Color.White,
            DialogResult = DialogResult.Cancel
        };
        btnCancel.FlatAppearance.BorderSize = 0;
        applyRounded(btnCancel, 6, Color.FromArgb(78, 78, 78));

        btnRow.Controls.Add(btnSave);
        btnRow.Controls.Add(btnCancel);
        root.Controls.Add(btnRow, 0, 2);

        dlg.Controls.Add(root);
        dlg.AcceptButton = btnSave;
        dlg.CancelButton = btnCancel;

        dlg.Shown += (_, _) => {
            var pref = root.GetPreferredSize(new Size(460, 0));
            dlg.ClientSize = new Size(Math.Max(460, pref.Width + 36), pref.Height + 36);
            txtPwd.Focus();
        };

        if (dlg.ShowDialog(owner) != DialogResult.OK || string.IsNullOrEmpty(txtPwd.Text))
            return false;

        try
        {
            bool ok = EnrollCredentials(".", Environment.UserName, txtPwd.Text);
            if (!ok) error = "WindowsLookService rejected credential save.";
            return ok;
        }
        catch (Exception ex)
        {
            error = "Could not reach WindowsLookService (run WindowsLook as Administrator): " + ex.Message;
            return false;
        }
    }
}







