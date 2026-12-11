namespace ScreenCapPlus;

sealed class TrayAppContext : ApplicationContext
{
    readonly NotifyIcon _tray;
    readonly List<FloatingShotForm> _shots = [];
    readonly Icon _icon;
    bool _capturing;

    public TrayAppContext()
    {
        _icon = AppIcon.Create();

        var menu = new ContextMenuStrip();
        menu.Items.Add("开始截图(&S)", null, (_, _) => BeginCapture());
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add("隐藏全部(&H)", null, (_, _) => SetAllVisible(false));
        menu.Items.Add("显示全部(&U)", null, (_, _) => SetAllVisible(true));
        menu.Items.Add("关闭全部(&C)", null, (_, _) => CloseAll());
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add("退出(&X)", null, (_, _) => ExitApp());

        _tray = new NotifyIcon
        {
            Icon = _icon,
            Text = "ScreenCapPlus — 点击开始截图",
            Visible = true,
            ContextMenuStrip = menu
        };
        _tray.MouseClick += (_, e) =>
        {
            if (e.Button == MouseButtons.Left)
                BeginCapture();
        };
    }

    void BeginCapture()
    {
        if (_capturing)
            return;

        _capturing = true;
        try
        {
            using var session = new CaptureSession();
            if (session.Run() != DialogResult.OK || session.ResultImage is null)
                return;

            var image = session.ResultImage!;
            var location = session.ResultBounds.Location;
            session.DetachResult();

            var shot = new FloatingShotForm(image, location);
            shot.FormClosed += (_, _) => _shots.Remove(shot);
            _shots.Add(shot);
            shot.Show();
        }
        finally
        {
            _capturing = false;
        }
    }

    void SetAllVisible(bool visible)
    {
        foreach (var shot in _shots.ToArray())
        {
            if (shot.IsDisposed)
                continue;
            shot.Visible = visible;
            if (visible)
            {
                shot.TopMost = true;
                shot.BringToFront();
            }
        }
    }

    void CloseAll()
    {
        foreach (var shot in _shots.ToArray())
        {
            if (!shot.IsDisposed)
                shot.Close();
        }
        _shots.Clear();
    }

    void ExitApp()
    {
        CloseAll();
        _tray.Visible = false;
        _tray.Dispose();
        _icon.Dispose();
        ExitThread();
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing)
        {
            _tray.Dispose();
            _icon.Dispose();
        }
        base.Dispose(disposing);
    }
}
