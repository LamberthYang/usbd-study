using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.IO.Ports;
using System.Management;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Windows.Forms;

namespace OtaHost
{
    public class OtaException : Exception
    {
        public OtaException(string message) : base(message) { }
    }

    public class OtaFrame
    {
        public byte Cmd;
        public byte Seq;
        public byte[] Payload;
    }

    public class OtaInfo
    {
        public int Role;
        public uint Size;
        public uint Crc;
        public uint Version;
        public uint ProtoVersion;
    }

    /// <summary>协议常量与编解码，与 project/iap/iap_config.h 一致</summary>
    public static class Proto
    {
        public const byte SOF0 = 0xAA;
        public const byte SOF1 = 0x55;
        public const int HEADER_LEN = 6;
        public const int CRC_LEN = 4;
        public const int MAX_DATA = 256;
        public const int MAX_PAYLOAD = 4 + MAX_DATA;

        public const byte CMD_PING = 0x01;
        public const byte CMD_GET_INFO = 0x02;
        public const byte CMD_ENTER_BOOT = 0x03;
        public const byte CMD_BEGIN = 0x10;
        public const byte CMD_DATA = 0x11;
        public const byte CMD_ABORT = 0x12;
        public const byte CMD_END = 0x20;
        public const byte CMD_RESET = 0x21;

        public const byte REPLY_FLAG = 0x80;
        public const int ROLE_APP = 0;
        public const int ROLE_BOOT = 1;

        private static readonly uint[] CrcTable = BuildCrcTable();

        private static uint[] BuildCrcTable()
        {
            uint[] table = new uint[256];
            for (uint i = 0; i < 256; i++)
            {
                uint c = i;
                for (int k = 0; k < 8; k++)
                {
                    if ((c & 1) != 0) c = 0xEDB88320U ^ (c >> 1);
                    else c = c >> 1;
                }
                table[i] = c;
            }
            return table;
        }

        public static uint Crc32(byte[] data, int offset, int count)
        {
            uint crc = 0xFFFFFFFFU;
            for (int i = 0; i < count; i++)
            {
                crc ^= data[offset + i];
                crc = (crc >> 8) ^ CrcTable[crc & 0xFF];
            }
            return ~crc;
        }

        public static uint ReadLe32(byte[] b, int o)
        {
            return (uint)b[o] |
                   ((uint)b[o + 1] << 8) |
                   ((uint)b[o + 2] << 16) |
                   ((uint)b[o + 3] << 24);
        }

        public static void PutLe32(byte[] b, int o, uint v)
        {
            b[o] = (byte)(v & 0xFF);
            b[o + 1] = (byte)((v >> 8) & 0xFF);
            b[o + 2] = (byte)((v >> 16) & 0xFF);
            b[o + 3] = (byte)((v >> 24) & 0xFF);
        }

        public static byte[] BuildFrame(byte cmd, byte seq, byte[] payload)
        {
            if (payload == null) payload = new byte[0];
            if (payload.Length > MAX_PAYLOAD) throw new OtaException("payload too long");

            byte[] body = new byte[4 + payload.Length];
            body[0] = cmd;
            body[1] = seq;
            body[2] = (byte)(payload.Length & 0xFF);
            body[3] = (byte)((payload.Length >> 8) & 0xFF);
            if (payload.Length > 0) Array.Copy(payload, 0, body, 4, payload.Length);

            uint crc = Crc32(body, 0, body.Length);
            byte[] frame = new byte[2 + body.Length + 4];
            frame[0] = SOF0;
            frame[1] = SOF1;
            Array.Copy(body, 0, frame, 2, body.Length);
            byte[] cb = BitConverter.GetBytes(crc);
            Array.Copy(cb, 0, frame, 2 + body.Length, 4);
            return frame;
        }

        public static string StatusName(byte status)
        {
            switch (status)
            {
                case 0: return "OK";
                case 1: return "ERR_CMD";
                case 2: return "ERR_PARAM";
                case 3: return "ERR_STATE";
                case 4: return "ERR_RANGE";
                case 5: return "ERR_FLASH";
                case 6: return "ERR_VERIFY";
                default: return "UNKNOWN";
            }
        }
    }

    /// <summary>USB 虚拟串口 OTA 协议设备对象</summary>
    public class OtaDevice : IDisposable
    {
        private readonly SerialPort sp;
        private readonly List<byte> rx = new List<byte>();
        private byte seq;

        public OtaDevice(string portName)
        {
            sp = new SerialPort();
            sp.PortName = portName;
            sp.BaudRate = 115200;
            sp.Parity = Parity.None;
            sp.DataBits = 8;
            sp.StopBits = StopBits.One;
            sp.Handshake = Handshake.None;
            sp.ReadTimeout = 200;
            sp.WriteTimeout = 2000;
            sp.DtrEnable = true;
            sp.RtsEnable = true;
            sp.Open();
            sp.DiscardInBuffer();
            sp.DiscardOutBuffer();
        }

        public void Close()
        {
            try { if (sp.IsOpen) sp.Close(); } catch { }
        }

        public void Dispose()
        {
            Close();
            try { sp.Dispose(); } catch { }
        }

        private OtaFrame ReadFrame(int timeoutMs)
        {
            Stopwatch sw = Stopwatch.StartNew();
            while (sw.ElapsedMilliseconds < timeoutMs)
            {
                while (true)
                {
                    byte[] arr = rx.ToArray();
                    int idx = -1;
                    for (int i = 0; i + 1 < arr.Length; i++)
                    {
                        if (arr[i] == Proto.SOF0 && arr[i + 1] == Proto.SOF1)
                        {
                            idx = i;
                            break;
                        }
                    }
                    if (idx < 0)
                    {
                        if (arr.Length > 0 && arr[arr.Length - 1] == Proto.SOF0)
                        {
                            rx.Clear();
                            rx.Add(Proto.SOF0);
                        }
                        else
                        {
                            rx.Clear();
                        }
                        break;
                    }
                    if (idx > 0)
                    {
                        rx.RemoveRange(0, idx);
                        arr = rx.ToArray();
                    }
                    if (arr.Length < Proto.HEADER_LEN) break;
                    int cmd = arr[2];
                    int s = arr[3];
                    int len = arr[4] | (arr[5] << 8);
                    if (len > Proto.MAX_PAYLOAD)
                    {
                        rx.RemoveRange(0, 2);
                        continue;
                    }
                    int total = Proto.HEADER_LEN + len + Proto.CRC_LEN;
                    if (arr.Length < total) break;

                    byte[] frame = new byte[total];
                    Array.Copy(arr, 0, frame, 0, total);
                    rx.RemoveRange(0, total);

                    uint crcRecv = Proto.ReadLe32(frame, Proto.HEADER_LEN + len);
                    uint crcCalc = Proto.Crc32(frame, 2, 4 + len);
                    if (crcRecv != crcCalc) continue;

                    byte[] payload = new byte[len];
                    if (len > 0) Array.Copy(frame, Proto.HEADER_LEN, payload, 0, len);
                    OtaFrame f = new OtaFrame();
                    f.Cmd = (byte)cmd;
                    f.Seq = (byte)s;
                    f.Payload = payload;
                    return f;
                }

                try
                {
                    int n = sp.BytesToRead;
                    if (n > 0)
                    {
                        byte[] tmp = new byte[n];
                        int got = sp.Read(tmp, 0, n);
                        for (int i = 0; i < got; i++) rx.Add(tmp[i]);
                    }
                    else
                    {
                        Thread.Sleep(10);
                    }
                }
                catch (TimeoutException) { }
                catch (Exception ex)
                {
                    throw new OtaException("串口读失败: " + ex.Message);
                }
            }
            throw new OtaException("等待设备应答超时");
        }

        public byte[] Request(byte cmd, byte[] payload, int timeoutMs, int retries)
        {
            if (payload == null) payload = new byte[0];
            seq++;
            byte s = seq;
            byte[] frame = Proto.BuildFrame(cmd, s, payload);
            string lastErr = "未知错误";

            for (int attempt = 0; attempt <= retries; attempt++)
            {
                try
                {
                    sp.Write(frame, 0, frame.Length);
                    Stopwatch sw = Stopwatch.StartNew();
                    while (sw.ElapsedMilliseconds < timeoutMs)
                    {
                        int rem = timeoutMs - (int)sw.ElapsedMilliseconds;
                        if (rem < 50) rem = 50;
                        OtaFrame resp = ReadFrame(rem);
                        byte expectCmd = (byte)((cmd | Proto.REPLY_FLAG) & 0xFF);
                        if (resp.Seq != s || resp.Cmd != expectCmd) continue;
                        if (resp.Payload.Length < 1) throw new OtaException("应答缺少状态字节");
                        byte status = resp.Payload[0];
                        if (status != 0)
                        {
                            throw new OtaException("设备返回错误: " + Proto.StatusName(status) + " (" + status + ")");
                        }
                        byte[] data = new byte[resp.Payload.Length - 1];
                        Array.Copy(resp.Payload, 1, data, 0, data.Length);
                        return data;
                    }
                    throw new OtaException("等待设备应答超时");
                }
                catch (Exception ex)
                {
                    lastErr = ex.Message;
                    Thread.Sleep(100);
                }
            }
            throw new OtaException(lastErr);
        }

        public int Ping()
        {
            byte[] data = Request(Proto.CMD_PING, null, 600, 0);
            if (data.Length < 1) throw new OtaException("PING 应答格式错误");
            return data[0];
        }

        public OtaInfo GetInfo()
        {
            byte[] data = Request(Proto.CMD_GET_INFO, null, 800, 0);
            if (data.Length < 13) throw new OtaException("GET_INFO 应答格式错误");
            OtaInfo info = new OtaInfo();
            info.Role = data[0];
            info.Size = Proto.ReadLe32(data, 1);
            info.Crc = Proto.ReadLe32(data, 5);
            info.Version = Proto.ReadLe32(data, 9);
            info.ProtoVersion = (data.Length >= 17) ? Proto.ReadLe32(data, 13) : 0U;
            return info;
        }
    }

    public class MainForm : Form
    {
        private readonly TextBox txtFile = new TextBox();
        private readonly Button btnBrowse = new Button();
        private readonly Label lblFileInfo = new Label();
        private readonly ComboBox cboPort = new ComboBox();
        private readonly Button btnRefresh = new Button();
        private readonly NumericUpDown numVersion = new NumericUpDown();
        private readonly Button btnStart = new Button();
        private readonly ProgressBar prg = new ProgressBar();
        private readonly Label lblStatus = new Label();
        private readonly TextBox txtLog = new TextBox();
        private volatile bool busy = false;
        private const string PortVidPid = "VID_28E9&PID_018A";
        private static readonly string LogFilePath =
            Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "OtaHost.log");

        public MainForm()
        {
            Text = "GD32F303 USB CDC OTA 烧录工具";
            ClientSize = new Size(660, 520);
            FormBorderStyle = FormBorderStyle.FixedSingle;
            MaximizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;

            Label lbl1 = new Label();
            lbl1.Text = "固件文件:";
            lbl1.SetBounds(14, 16, 70, 20);
            Controls.Add(lbl1);

            txtFile.SetBounds(90, 12, 430, 24);
            Controls.Add(txtFile);

            btnBrowse.Text = "选择文件...";
            btnBrowse.SetBounds(530, 10, 110, 28);
            btnBrowse.Click += new EventHandler(OnBrowse);
            Controls.Add(btnBrowse);

            lblFileInfo.SetBounds(90, 42, 560, 20);
            lblFileInfo.ForeColor = Color.DimGray;
            lblFileInfo.Text = "请选择 .bin 固件文件";
            Controls.Add(lblFileInfo);

            Label lblPort = new Label();
            lblPort.Text = "串口号:";
            lblPort.SetBounds(14, 72, 70, 20);
            Controls.Add(lblPort);

            cboPort.SetBounds(90, 68, 140, 24);
            cboPort.DropDownStyle = ComboBoxStyle.DropDownList;
            Controls.Add(cboPort);

            btnRefresh.Text = "刷新";
            btnRefresh.SetBounds(240, 66, 70, 28);
            btnRefresh.Click += new EventHandler(OnRefreshPorts);
            Controls.Add(btnRefresh);

            Label lblVer = new Label();
            lblVer.Text = "版本号:";
            lblVer.SetBounds(330, 72, 60, 20);
            Controls.Add(lblVer);

            numVersion.SetBounds(395, 68, 100, 24);
            numVersion.Minimum = 0;
            numVersion.Maximum = 999999999;
            numVersion.Value = 1;
            Controls.Add(numVersion);

            btnStart.Text = "开始烧录";
            btnStart.SetBounds(530, 64, 110, 34);
            btnStart.Font = new Font(btnStart.Font, FontStyle.Bold);
            btnStart.Click += new EventHandler(OnStart);
            Controls.Add(btnStart);

            prg.SetBounds(14, 112, 626, 22);
            prg.Minimum = 0;
            prg.Maximum = 100;
            Controls.Add(prg);

            lblStatus.SetBounds(14, 138, 626, 20);
            lblStatus.Text = "就绪";
            Controls.Add(lblStatus);

            txtLog.SetBounds(14, 164, 626, 340);
            txtLog.Multiline = true;
            txtLog.ReadOnly = true;
            txtLog.ScrollBars = ScrollBars.Vertical;
            txtLog.BackColor = Color.White;
            Controls.Add(txtLog);

            Load += new EventHandler(OnFormLoad);
            FormClosing += new FormClosingEventHandler(OnFormClosing);
        }

        private void OnFormLoad(object sender, EventArgs e)
        {
            string defaultBin = Path.GetFullPath(Path.Combine(
                AppDomain.CurrentDomain.BaseDirectory, @"..\..\project\Objects\Template.bin"));
            if (File.Exists(defaultBin))
            {
                txtFile.Text = defaultBin;
                UpdateFileInfo();
            }
            RefreshPorts();
        }

        private void OnRefreshPorts(object sender, EventArgs e)
        {
            RefreshPorts();
        }

        private static List<string> FindOtaPorts()
        {
            List<string> result = new List<string>();
            try
            {
                ManagementObjectSearcher searcher = new ManagementObjectSearcher(
                    "SELECT Name FROM Win32_PnPEntity WHERE PNPDeviceID LIKE '%" + PortVidPid + "%'");
                foreach (ManagementObject obj in searcher.Get())
                {
                    string name = obj["Name"] as string;
                    if (string.IsNullOrEmpty(name)) continue;
                    Match m = Regex.Match(name, @"\((COM\d+)\)");
                    if (m.Success && !result.Contains(m.Groups[1].Value))
                    {
                        result.Add(m.Groups[1].Value);
                    }
                }
            }
            catch { }
            return result;
        }

        private void RefreshPorts()
        {
            string selected = cboPort.SelectedItem as string;
            if (selected == null && cboPort.Items.Count > 0) selected = cboPort.Items[0] as string;

            List<string> otaPorts = FindOtaPorts();
            List<string> ports = new List<string>(SerialPort.GetPortNames());
            foreach (string p in otaPorts)
            {
                if (!ports.Contains(p)) ports.Add(p);
            }
            ports.Sort();

            cboPort.BeginUpdate();
            cboPort.Items.Clear();
            foreach (string p in ports) cboPort.Items.Add(p);
            cboPort.EndUpdate();

            if (cboPort.Items.Count > 0)
            {
                if (selected != null && cboPort.Items.Contains(selected)) cboPort.SelectedItem = selected;
                else if (otaPorts.Count > 0 && cboPort.Items.Contains(otaPorts[0])) cboPort.SelectedItem = otaPorts[0];
                else cboPort.SelectedIndex = 0;
            }
        }

        private void OnBrowse(object sender, EventArgs e)
        {
            using (OpenFileDialog dlg = new OpenFileDialog())
            {
                dlg.Title = "选择固件文件";
                dlg.Filter = "BIN 固件 (*.bin)|*.bin|所有文件 (*.*)|*.*";
                string dir = Path.GetFullPath(Path.Combine(
                    AppDomain.CurrentDomain.BaseDirectory, @"..\..\project\Objects"));
                if (Directory.Exists(dir)) dlg.InitialDirectory = dir;
                if (dlg.ShowDialog(this) == DialogResult.OK)
                {
                    txtFile.Text = dlg.FileName;
                    UpdateFileInfo();
                }
            }
        }

        private void UpdateFileInfo()
        {
            try
            {
                string path = txtFile.Text.Trim();
                if (!File.Exists(path)) { lblFileInfo.Text = "文件不存在"; return; }
                byte[] raw = File.ReadAllBytes(path);
                int pad = (4 - (raw.Length % 4)) % 4;
                byte[] image = new byte[raw.Length + pad];
                Array.Copy(raw, 0, image, 0, raw.Length);
                for (int i = raw.Length; i < image.Length; i++) image[i] = 0xFF;
                uint crc = Proto.Crc32(image, 0, image.Length);
                lblFileInfo.Text = string.Format("大小: {0} 字节   CRC32: {1:X8}", raw.Length, crc);
                prg.Value = 0;
            }
            catch (Exception ex)
            {
                lblFileInfo.Text = "读取文件失败: " + ex.Message;
            }
        }

        private void OnStart(object sender, EventArgs e)
        {
            if (busy) return;
            string file = txtFile.Text.Trim();
            if (!File.Exists(file))
            {
                MessageBox.Show(this, "请选择有效的 .bin 固件文件", "提示",
                    MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            string port = cboPort.SelectedItem as string;
            if (string.IsNullOrEmpty(port))
            {
                MessageBox.Show(this, "请选择串口号（若列表为空请点刷新）", "提示",
                    MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }

            int version = (int)numVersion.Value;
            try
            {
                File.AppendAllText(LogFilePath,
                    Environment.NewLine + "=== " + DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss") + " ===" + Environment.NewLine,
                    Encoding.UTF8);
            }
            catch { }
            txtLog.Clear();
            prg.Value = 0;
            lblStatus.ForeColor = SystemColors.ControlText;
            lblStatus.Text = "准备中...";
            SetBusy(true);

            Thread th = new Thread(delegate()
            {
                RunOta(file, port, version);
            });
            th.IsBackground = true;
            th.Start();
        }

        private void OnFormClosing(object sender, FormClosingEventArgs e)
        {
            if (busy)
            {
                e.Cancel = true;
                MessageBox.Show(this, "正在烧录中，请等待完成", "提示",
                    MessageBoxButtons.OK, MessageBoxIcon.Information);
            }
        }

        private void SetBusy(bool value)
        {
            busy = value;
            btnBrowse.Enabled = !value;
            btnRefresh.Enabled = !value;
            cboPort.Enabled = !value;
            numVersion.Enabled = !value;
            btnStart.Enabled = !value;
            btnStart.Text = value ? "烧录中..." : "开始烧录";
        }

        private void UiLog(string msg)
        {
            string line = "[" + DateTime.Now.ToString("HH:mm:ss") + "] " + msg;
            try { File.AppendAllText(LogFilePath, line + Environment.NewLine, Encoding.UTF8); } catch { }
            if (IsDisposed) return;
            try
            {
                BeginInvoke((Action)delegate
                {
                    txtLog.AppendText(line + Environment.NewLine);
                });
            }
            catch { }
        }

        private void UiProgress(int percent)
        {
            if (IsDisposed) return;
            try
            {
                BeginInvoke((Action)delegate
                {
                    if (percent < 0) percent = 0;
                    if (percent > 100) percent = 100;
                    prg.Value = percent;
                    lblStatus.Text = "烧录中... " + percent + "%";
                });
            }
            catch { }
        }

        private void UiFinish(bool ok, string status)
        {
            if (IsDisposed) return;
            try
            {
                BeginInvoke((Action)delegate
                {
                    SetBusy(false);
                    lblStatus.Text = status;
                    lblStatus.ForeColor = ok ? Color.DarkGreen : Color.Firebrick;
                    if (ok)
                    {
                        prg.Value = 100;
                        MessageBox.Show(this, "烧录成功，设备已重启运行新固件", "完成",
                            MessageBoxButtons.OK, MessageBoxIcon.Information);
                    }
                    else
                    {
                        MessageBox.Show(this, "烧录失败，详情请查看日志", "失败",
                            MessageBoxButtons.OK, MessageBoxIcon.Error);
                    }
                });
            }
            catch { }
        }

        private static bool TryConnectOnce(string preferredPort, out OtaDevice dev, out int role,
                                           out string usedPort, out string lastError)
        {
            dev = null;
            role = -1;
            usedPort = "";
            lastError = "";

            List<string> cands = new List<string>();
            if (!string.IsNullOrEmpty(preferredPort)) cands.Add(preferredPort);
            foreach (string p in FindOtaPorts())
            {
                if (!cands.Contains(p)) cands.Add(p);
            }

            foreach (string p in cands)
            {
                OtaDevice d = null;
                try
                {
                    d = new OtaDevice(p);
                    int r = d.Ping();
                    dev = d;
                    role = r;
                    usedPort = p;
                    return true;
                }
                catch (Exception ex)
                {
                    lastError = p + ": " + ex.Message;
                    if (d != null) d.Dispose();
                }
            }
            return false;
        }

        private OtaDevice ConnectForRole(int targetRole, int timeoutMs, string preferred,
                                         Action<string> log, out string usedPort)
        {
            Stopwatch sw = Stopwatch.StartNew();
            string lastErr = "";
            while (sw.ElapsedMilliseconds < timeoutMs)
            {
                OtaDevice d;
                int r;
                string p;
                string err;
                if (TryConnectOnce(preferred, out d, out r, out p, out err))
                {
                    if (r == targetRole)
                    {
                        log(string.Format("已连接 {0} ({1})",
                            p, targetRole == Proto.ROLE_BOOT ? "Bootloader" : "App"));
                        usedPort = p;
                        return d;
                    }
                    d.Dispose();
                    lastErr = p + ": 设备角色不匹配 (role=" + r + ")";
                }
                else if (err.Length > 0)
                {
                    lastErr = err;
                }
                Thread.Sleep(200);
            }
            usedPort = preferred;
            string hint = "";
            if (lastErr.Contains("没有发挥作用") || lastErr.Contains("拒绝访问") ||
                lastErr.Contains("Access") || lastErr.Contains("busy"))
            {
                hint = "（请关闭占用串口的程序，并把 USB 线拔下来重插一次再试）";
            }
            throw new OtaException("等待设备进入目标模式超时: " + lastErr + hint);
        }

        private void RunOta(string file, string port, int version)
        {
            OtaDevice dev = null;
            try
            {
                byte[] raw = File.ReadAllBytes(file);
                if (raw.Length < 8) throw new OtaException("固件文件太小");
                int pad = (4 - (raw.Length % 4)) % 4;
                byte[] image = new byte[raw.Length + pad];
                Array.Copy(raw, 0, image, 0, raw.Length);
                for (int i = raw.Length; i < image.Length; i++) image[i] = 0xFF;
                if (image.Length > 0x77800)
                {
                    throw new OtaException("固件大小 " + image.Length + " 超过 App 分区上限 478KB");
                }
                uint crc = Proto.Crc32(image, 0, image.Length);

                UiLog("固件: " + file);
                UiLog(string.Format("大小: {0} 字节 (原始 {1})，CRC32: {2:X8}，版本: {3}",
                    image.Length, raw.Length, crc, version));

                // 先尝试直接连接，根据当前角色决定是否请求进入 Bootloader
                OtaDevice dev0;
                int role0;
                string usedPort;
                string connErr;
                bool hasDevice = TryConnectOnce(port, out dev0, out role0, out usedPort, out connErr);
                if (!hasDevice)
                {
                    UiLog("首次连接未成功: " + connErr);
                    dev = ConnectForRole(Proto.ROLE_BOOT, 10000, port, UiLog, out usedPort);
                }
                else if (role0 == Proto.ROLE_APP)
                {
                    UiLog("当前为 App (" + usedPort + ")，发送进入 Bootloader 命令...");
                    dev = dev0;
                    dev0 = null;
                    try
                    {
                        dev.Request(Proto.CMD_ENTER_BOOT, null, 3000, 0);
                    }
                    catch (Exception ex)
                    {
                        UiLog("发送 ENTER_BOOT 失败: " + ex.Message);
                        dev.Dispose();
                        dev = null;
                        throw;
                    }
                    dev.Dispose();
                    dev = null;
                    dev = ConnectForRole(Proto.ROLE_BOOT, 10000, port, UiLog, out usedPort);
                }
                else if (role0 == Proto.ROLE_BOOT)
                {
                    UiLog("已连接 " + usedPort + " (Bootloader)");
                    dev = dev0;
                    dev0 = null;
                }
                else
                {
                    if (dev0 != null) dev0.Dispose();
                    dev = ConnectForRole(Proto.ROLE_BOOT, 10000, port, UiLog, out usedPort);
                }

                OtaInfo info = dev.GetInfo();
                UiLog(string.Format("Bootloader 中记录的 App: size={0} crc={1:X8} ver={2}，协议版本={3}",
                    info.Size, info.Crc, info.Version, info.ProtoVersion));
                if (info.ProtoVersion < 2U)
                {
                    UiLog("提示：当前 Bootloader 是旧版本（协议<2，不支持复位前 USB 断开），建议重新烧录最新 Bootloader");
                }

                UiStatus("开始下载...");
                byte[] begin = new byte[12];
                Proto.PutLe32(begin, 0, (uint)image.Length);
                Proto.PutLe32(begin, 4, crc);
                Proto.PutLe32(begin, 8, (uint)version);
                dev.Request(Proto.CMD_BEGIN, begin, 3000, 1);

                int offset = 0;
                int lastReport = 0;
                while (offset < image.Length)
                {
                    int take = Math.Min(Proto.MAX_DATA, image.Length - offset);
                    byte[] pl = new byte[4 + take];
                    Proto.PutLe32(pl, 0, (uint)offset);
                    Array.Copy(image, offset, pl, 4, take);
                    try
                    {
                        dev.Request(Proto.CMD_DATA, pl, 5000, 2);
                    }
                    catch (Exception ex)
                    {
                        UiLog(string.Format("写入失败 offset={0}: {1}", offset, ex.Message));
                        try { dev.Request(Proto.CMD_ABORT, null, 1000, 0); } catch { }
                        throw;
                    }
                    offset += take;
                    UiProgress((int)((long)offset * 100 / image.Length));
                    if (offset - lastReport >= 8192 || offset == image.Length)
                    {
                        lastReport = offset;
                        UiLog(string.Format("  {0} / {1}  ({2:F1}%)",
                            offset, image.Length, 100.0 * offset / image.Length));
                    }
                }

                UiStatus("校验并写入信息页...");
                dev.Request(Proto.CMD_END, null, 12000, 0);
                UiLog("校验通过，复位重启...");
                try { dev.Request(Proto.CMD_RESET, null, 2000, 0); } catch { }
                dev.Dispose();
                dev = null;

                // 等待重新枚举为 App 并核对信息
                Stopwatch sw = Stopwatch.StartNew();
                string lastErr = "";
                while (sw.ElapsedMilliseconds < 10000)
                {
                    OtaDevice d2 = null;
                    try
                    {
                        int r;
                        string p2;
                        bool okConn = TryConnectOnce(port, out d2, out r, out p2, out lastErr);
                        if (okConn && r == Proto.ROLE_APP)
                        {
                            OtaInfo ai = d2.GetInfo();
                            d2.Dispose();
                            d2 = null;
                            if (ai.Size == (uint)image.Length && ai.Crc == crc)
                            {
                                UiLog(string.Format("升级完成并校验通过: size={0} crc={1:X8} ver={2}",
                                    ai.Size, ai.Crc, ai.Version));
                                UiFinish(true, "烧录成功");
                                return;
                            }
                            UiLog(string.Format("App 已启动，但信息不一致: size={0} crc={1:X8} ver={2}",
                                ai.Size, ai.Crc, ai.Version));
                            UiFinish(false, "校验不一致");
                            return;
                        }
                        if (d2 != null) d2.Dispose();
                    }
                    catch (Exception ex)
                    {
                        lastErr = ex.Message;
                        if (d2 != null) d2.Dispose();
                    }
                    Thread.Sleep(300);
                }
                UiLog("提示：若此时拔插 USB 线后 App 串口出现，说明复位前 USB 断开没有生效（确认已烧录最新 Bootloader）");
                throw new OtaException("等待 App 重新枚举超时" +
                    (lastErr.Length > 0 ? ": " + lastErr : ""));
            }
            catch (Exception ex)
            {
                UiLog("烧录失败: " + ex.Message);
                UiFinish(false, "烧录失败");
            }
            finally
            {
                if (dev != null) dev.Dispose();
            }
        }

        private void UiStatus(string text)
        {
            if (IsDisposed) return;
            try
            {
                BeginInvoke((Action)delegate
                {
                    lblStatus.Text = text;
                });
            }
            catch { }
        }
    }

    static class Program
    {
        [STAThread]
        static int Main(string[] args)
        {
            if (args != null && args.Length > 0 && args[0] == "--selftest")
            {
                byte[] data = Encoding.ASCII.GetBytes("123456789");
                uint crc = Proto.Crc32(data, 0, data.Length);
                Console.WriteLine("CRC32(123456789)=" + crc.ToString("X8"));
                if (crc != 0xCBF43926U) return 1;
                byte[] pl = new byte[] { 1, 2, 3, 4 };
                byte[] fr = Proto.BuildFrame(Proto.CMD_RESET, 7, pl);
                if (fr[0] != Proto.SOF0 || fr[1] != Proto.SOF1 ||
                    fr[2] != Proto.CMD_RESET || fr[3] != 7 ||
                    fr[4] != 4 || fr[5] != 0) return 2;
                if (Proto.ReadLe32(fr, Proto.HEADER_LEN + 4) !=
                    Proto.Crc32(fr, 2, 4 + pl.Length)) return 3;
                Console.WriteLine("SelfTest OK");
                return 0;
            }

            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new MainForm());
            return 0;
        }
    }
}
