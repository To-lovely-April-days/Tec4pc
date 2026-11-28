using System.Net.Security;
using System.Net.Sockets;
using System.Security.Authentication;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Tec.Drivers.TouchPanel;

/// <summary>触摸屏那头不答应时抛这个，Message 就是它回的那句话（「这个通道正在跑序列…」「触摸屏上关了允许远程控制…」）。</summary>
public sealed class PanelRefusedException : InvalidOperationException
{
    public PanelRefusedException(string message) : base(message) { }
}

/// <summary>
/// 和触摸屏控制核心说话的那条线：一行一条 JSON 命令，一行一条应答（协议见 hmi-cpp/core/app/core_app.cpp 开头的命令表）。
///
/// 一次只走一条命令（串行），因为应答是按顺序回的、没有编号可对。
/// 线断了不在这里重试命令——命令重发可能把同一件事做两遍（比如再开一次加料）；
/// 这里只负责下一条命令来的时候重新连。断没断、要不要报，由上面的会话按轮询结果说。
///
/// 这条线是加密的（TLS）。触摸屏那头没有账号密码，认的是它那张自签证书的**指纹**：
/// 第一次连上来把看到的指纹记在 LastFingerprint 上，人拿它和触摸屏「设置 → 通信设置 → 设备证书」
/// 上那串对一眼，对上了填进设备参数里的「设备指纹」。以后每次连都比一遍，对不上就不连——
/// 这是防止有人在网上冒充这台设备的唯一一道门（用户 2026-11-29）。
/// </summary>
internal sealed class PanelClient : IAsyncDisposable
{
    private readonly string _host;
    private readonly int _port;
    private readonly string _pin;            // 认过的指纹；空 = 还没认过（第一次连）
    private readonly TimeSpan _timeout;
    private readonly SemaphoreSlim _gate = new(1, 1);
    private TcpClient? _tcp;
    private StreamReader? _reader;
    private Stream? _stream;

    public PanelClient(string host, int port, string? fingerprint = null, TimeSpan? timeout = null)
    {
        _host = host;
        _port = port;
        _pin = Normalize(fingerprint);
        _timeout = timeout ?? TimeSpan.FromSeconds(3);
    }

    public string Endpoint => $"{_host}:{_port}";

    /// <summary>最近一次连上时，对面那张证书的指纹（大写十六进制、冒号分隔）。第一次连设备时拿它给人核对。</summary>
    public string LastFingerprint { get; private set; } = "";

    /// <summary>这条线有没有加密。触摸屏还是老版本（没有证书）时会是 false。</summary>
    public bool Encrypted { get; private set; }

    private bool _plainOnly;                 // 这台触摸屏不会加密，已经试过了：后面重连就别再试一遍

    /// <summary>发一条命令、等一行应答。连不上 / 超时抛 IOException；触摸屏回 ok=false 抛 PanelRefusedException。</summary>
    public async Task<JsonObject> AskAsync(JsonObject command, CancellationToken ct)
    {
        await _gate.WaitAsync(ct).ConfigureAwait(false);
        try
        {
            using var limit = CancellationTokenSource.CreateLinkedTokenSource(ct);
            limit.CancelAfter(_timeout);
            try
            {
                if (_tcp is null) await ConnectAsync(limit.Token).ConfigureAwait(false);
                var line = Encoding.UTF8.GetBytes(command.ToJsonString() + "\n");
                await _stream!.WriteAsync(line, limit.Token).ConfigureAwait(false);
                var reply = await _reader!.ReadLineAsync(limit.Token).ConfigureAwait(false)
                            ?? throw new IOException("触摸屏把连接断开了");
                var obj = JsonNode.Parse(reply) as JsonObject ?? throw new IOException("触摸屏回的不是一条合法的应答");
                if (obj["ok"]?.GetValue<bool>() != true)
                    throw new PanelRefusedException(obj["error"]?.GetValue<string>() ?? "触摸屏没有答应这条命令");
                return obj;
            }
            catch (PanelRefusedException) { throw; }
            catch (OperationCanceledException) when (!ct.IsCancellationRequested)
            {
                Drop();
                throw new IOException($"触摸屏 {Endpoint} 在 {_timeout.TotalSeconds:0} 秒内没有应答");
            }
            catch (Exception ex) when (ex is SocketException or IOException or JsonException or ObjectDisposedException)
            {
                // 这条线已经说不清走到哪了（半条命令、半条应答），整条丢掉，下次重新连
                Drop();
                throw ex as IOException ?? new IOException($"连不上触摸屏 {Endpoint}：{ex.Message}", ex);
            }
        }
        finally { _gate.Release(); }
    }

    public Task<JsonObject> AskAsync(string cmd, CancellationToken ct) => AskAsync(new JsonObject { ["cmd"] = cmd }, ct);

    private async Task ConnectAsync(CancellationToken ct)
    {
        var tcp = new TcpClient { NoDelay = true };
        try
        {
            await tcp.ConnectAsync(_host, _port, ct).ConfigureAwait(false);
        }
        catch
        {
            tcp.Dispose();
            throw;
        }

        if (_plainOnly) { tcp.Dispose(); await ConnectPlainAsync(ct).ConfigureAwait(false); return; }

        Stream stream;
        try
        {
            var ssl = new SslStream(tcp.GetStream(), leaveInnerStreamOpen: false);
            await ssl.AuthenticateAsClientAsync(new SslClientAuthenticationOptions
            {
                TargetHost = _host,
                // 证书是设备自己签的，也不一定写着这个 IP：链和名字都不查，认的就是指纹
                RemoteCertificateValidationCallback = CheckFingerprint,
                CertificateRevocationCheckMode = X509RevocationMode.NoCheck
            }, ct).ConfigureAwait(false);
            stream = ssl;
            Encrypted = true;
        }
        catch (Exception ex) when (ex is AuthenticationException or IOException or SocketException)
        {
            tcp.Dispose();
            // 指纹对不上是唯一一种「说什么也不连」的情况：这时候对面很可能根本不是这台设备
            if (_pin.Length > 0 && LastFingerprint.Length > 0 && LastFingerprint != _pin)
                throw new IOException($"触摸屏 {Endpoint} 的证书指纹和记下的那串对不上（现在是 {LastFingerprint}，记的是 {_pin}）：" +
                                      "要么这台设备换过证书，要么连上的根本不是它。核对触摸屏「设置 → 通信设置 → 设备证书」上那串。", ex);
            // 认过指纹以后就不再退回明文：退了等于这道门白装
            if (_pin.Length > 0)
                throw new IOException($"触摸屏 {Endpoint} 的加密连接没建起来：{ex.Message}", ex);
            // 还没认过指纹、对面又不会加密（老版本的触摸屏）：照明文连，上面会把「没加密」说出来。
            // 记一笔，这条线后面重连就直接走明文，不用每次都先撞一次握手
            _plainOnly = true;
            await ConnectPlainAsync(ct).ConfigureAwait(false);
            return;
        }

        _tcp = tcp;
        _stream = stream;
        _reader = new StreamReader(_stream, new UTF8Encoding(false), false, 8192, leaveOpen: true);
    }

    private async Task ConnectPlainAsync(CancellationToken ct)
    {
        var tcp = new TcpClient { NoDelay = true };
        try
        {
            await tcp.ConnectAsync(_host, _port, ct).ConfigureAwait(false);
        }
        catch
        {
            tcp.Dispose();
            throw;
        }
        _tcp = tcp;
        _stream = tcp.GetStream();
        _reader = new StreamReader(_stream, new UTF8Encoding(false), false, 8192, leaveOpen: true);
        Encrypted = false;
        LastFingerprint = "";
    }

    // 握手时触摸屏把证书递过来，这里只做一件事：算指纹，和记下的那串比
    private bool CheckFingerprint(object sender, X509Certificate? cert, X509Chain? chain, SslPolicyErrors errors)
    {
        if (cert is null) return false;
        LastFingerprint = FingerprintOf(cert);
        if (_pin.Length == 0) return true;              // 还没认过：先连上，把指纹给人看
        return LastFingerprint == _pin;
    }

    /// <summary>证书指纹：整张证书的 SHA-256，写成 A1:B2:… —— 和触摸屏设置页上显示的那串是同一个算法。</summary>
    public static string FingerprintOf(X509Certificate cert)
        => string.Join(":", SHA256.HashData(cert.GetRawCertData()).Select(b => b.ToString("X2")));

    /// <summary>人填进来的指纹可能带空格、小写、没有冒号：都归一成「大写十六进制 + 冒号」再比。</summary>
    public static string Normalize(string? fingerprint)
    {
        if (string.IsNullOrWhiteSpace(fingerprint)) return "";
        var hex = new string(fingerprint.Where(Uri.IsHexDigit).ToArray()).ToUpperInvariant();
        if (hex.Length != 64) return hex;               // 不是 32 字节：原样留着，比的时候自然对不上
        return string.Join(":", Enumerable.Range(0, 32).Select(i => hex.Substring(i * 2, 2)));
    }

    private void Drop()
    {
        try { _reader?.Dispose(); } catch { }
        try { _stream?.Dispose(); } catch { }      // 加密时这一层是 SslStream，要自己关
        try { _tcp?.Dispose(); } catch { }
        _reader = null; _stream = null; _tcp = null;
    }

    public async ValueTask DisposeAsync()
    {
        await _gate.WaitAsync().ConfigureAwait(false);
        try { Drop(); }
        finally { _gate.Release(); }
        _gate.Dispose();
    }
}
