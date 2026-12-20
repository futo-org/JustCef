using JustCef.Tests.Infrastructure;
using Xunit;
using static JustCef.JustCefProcess;

namespace JustCef.Tests.Unit;

[Trait("Category", "Unit")]
public class WindowCreateOptionsTests
{
    private static readonly TimeSpan Wait = TimeSpan.FromSeconds(10);

    [Fact]
    public async Task CaptionButtonsRequireExplicitOptIn()
    {
        using var peer = new PipePeer();
        var options = new WindowCreateOptions { Frameless = true };
        var first = peer.Process.CreateWindowAsync(options);
        var ordinary = peer.Take(PacketType.Request, Wait);
        peer.Send(ordinary.RequestId, PacketType.Response, ordinary.Opcode, Wire.Ok(w => w.Write(7)));
        await first.WithTimeout(Wait);

        var second = peer.Process.CreateWindowAsync(options with { CaptionButtonsEnabled = true });
        var enabled = peer.Take(PacketType.Request, Wait);
        Assert.Equal(ordinary.Body, enabled.Body[..^1]);
        Assert.Equal(1, enabled.Body[^1]);
        peer.Send(enabled.RequestId, PacketType.Response, enabled.Opcode, Wire.Ok(w => w.Write(8)));
        await second.WithTimeout(Wait);
    }

    [Fact]
    public async Task DefaultsAreOpaqueFramedAndShown()
    {
        var options = new WindowCreateOptions();
        Assert.False(options.Transparent);
        Assert.False(options.CaptionButtonsEnabled);
        Assert.False(options.Frameless);
        Assert.True(options.Shown);
        Assert.True(options.Resizable);
        Assert.True(options.Centered);

        using var peer = new PipePeer();
        await Assert.ThrowsAsync<ArgumentException>(() => peer.Process.CreateWindowAsync(options with { Transparent = true }));
        await Assert.ThrowsAsync<ArgumentNullException>(() => peer.Process.CreateWindowAsync((WindowCreateOptions)null!));
        await Assert.ThrowsAsync<ArgumentException>(() => peer.Process.CreateWindowAsync(options with { CaptionButtonsEnabled = true }));
        Assert.Empty(peer.Received);
    }
}
