using JustCef.Tests.Infrastructure;
using Xunit;
using static JustCef.JustCefProcess;

namespace JustCef.Tests.Unit;

[Trait("Category", "Unit")]
public class TransparencyTests
{
    private static readonly TimeSpan Wait = TimeSpan.FromSeconds(10);

    [Fact]
    public async Task TransparencyIsTrailingWindowCreateField()
    {
        using var peer = new PipePeer();
        var options = new WindowCreateOptions
        {
            Url = "https://app/",
            MinimumWidth = 320,
            MinimumHeight = 240,
            PreferredWidth = 800,
            PreferredHeight = 600,
            Frameless = true,
            Title = "Alpha",
            AppId = "justcef.alpha",
        };
        var opaque = peer.Process.CreateWindowAsync(options);
        var ordinaryRequest = peer.Take(PacketType.Request, Wait);
        Assert.Equal((byte)OpcodeController.WindowCreate, ordinaryRequest.Opcode);
        Assert.Equal(0, ordinaryRequest.Body[^1]);
        peer.Send(ordinaryRequest.RequestId, PacketType.Response, ordinaryRequest.Opcode, Wire.Ok(w => w.Write(7)));
        Assert.Equal(7, (await opaque.WithTimeout(Wait)).Identifier);

        var transparent = peer.Process.CreateWindowAsync(options with { Transparent = true });
        var transparentRequest = peer.Take(PacketType.Request, Wait);
        Assert.Equal((byte)OpcodeController.WindowCreate, transparentRequest.Opcode);
        Assert.Equal(ordinaryRequest.Body[..^1], transparentRequest.Body[..^1]);
        Assert.Equal(1, transparentRequest.Body[^1]);
        peer.Send(transparentRequest.RequestId, PacketType.Response, transparentRequest.Opcode, Wire.Ok(w => w.Write(8)));
        Assert.Equal(8, (await transparent.WithTimeout(Wait)).Identifier);
    }

    [Fact]
    public async Task TransparentFramedWindowIsRejectedBeforeSending()
    {
        using var peer = new PipePeer();
        await Assert.ThrowsAsync<ArgumentException>(() =>
            peer.Process.CreateWindowAsync(new WindowCreateOptions { Transparent = true }));
        Assert.Empty(peer.Received);
        Assert.Equal(0, peer.Process.PendingCallCount);
    }
}
