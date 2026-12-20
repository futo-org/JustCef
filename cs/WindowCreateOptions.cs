namespace JustCef;

public sealed record WindowCreateOptions
{
    public string Url { get; init; } = "";
    public int MinimumWidth { get; init; }
    public int MinimumHeight { get; init; }
    public int PreferredWidth { get; init; }
    public int PreferredHeight { get; init; }
    public bool Fullscreen { get; init; }
    public bool ContextMenuEnable { get; init; }
    public bool Shown { get; init; } = true;
    public bool DeveloperToolsEnabled { get; init; }
    public bool Resizable { get; init; } = true;
    public bool CaptionButtonsEnabled { get; init; }
    public bool Frameless { get; init; }
    public bool Centered { get; init; } = true;
    public bool LogConsole { get; init; }
    public string? Title { get; init; }
    public string? IconPath { get; init; }
    public string? AppId { get; init; }

    public bool ProxyRequests { get; init; }
    public Func<JustCefWindow, IPCRequest, Task<IPCResponse?>>? RequestProxy { get; init; }
    public TimeSpan? ProxyOpenTimeout { get; init; }

    public bool ModifyRequests { get; init; }
    public bool ModifyRequestBody { get; init; }
    public Func<JustCefWindow, IPCRequest, IPCRequest?>? RequestModifier { get; init; }
    public TimeSpan? ModifyTimeout { get; init; }
    public JustCefProcess.ModifyTimeoutPolicy ModifyTimeoutPolicy { get; init; } = JustCefProcess.ModifyTimeoutPolicy.Continue;

    public bool BridgeEnabled { get; init; }
    public Func<JustCefWindow, string, string?, Task<string?>>? BridgeRpcHandler { get; init; }

    public bool ViewsEnabled { get; init; }
    public Func<JustCefView, Task>? ViewCreatedHandler { get; init; }

    public bool Transparent { get; init; }
}
