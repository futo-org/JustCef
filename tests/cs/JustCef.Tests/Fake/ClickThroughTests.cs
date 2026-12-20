using JustCef.Tests.Infrastructure;
using Xunit;

namespace JustCef.Tests.Fake;

[Trait("Category", "Fake")]
public class ClickThroughTests
{
    [Fact]
    public Task ModesDefaultOffAndReachTheWindow() => TestUtil.RunScenario(async () =>
    {
        await using var harness = await FakeNativeHarness.StartAsync();
        var window = await harness.Process.CreateWindowAsync(new WindowCreateOptions
        {
            Url = "https://app/",
            MinimumWidth = 320,
            MinimumHeight = 240,
            Frameless = true,
            Transparent = true,
        });
        async Task<int> ModeAsync() => (int)(await harness.StateAsync())["windows"]!.AsArray()
            .Single(w => (int)w!["id"]! == window.Identifier)!["clickThrough"]!;

        Assert.Equal(0, await ModeAsync());
        foreach (var mode in new[] { ClickThroughMode.Content, ClickThroughMode.Window, ClickThroughMode.Off })
        {
            await window.SetClickThroughAsync(mode);
            Assert.Equal((int)mode, await ModeAsync());
        }
        await Assert.ThrowsAsync<ArgumentOutOfRangeException>(() => window.SetClickThroughAsync((ClickThroughMode)3));
        Assert.Equal(0, await ModeAsync());
        Assert.Equal(0, await harness.ViolationsAsync());
    }, TimeSpan.FromSeconds(60));
}
