namespace ScreenCapPlus;

sealed class FloatingShotForm : Form
{
    readonly Bitmap _image;
    Point _dragOffset;
    bool _dragging;

    public FloatingShotForm(Bitmap image, Point screenLocation)
    {
        _image = image;

        FormBorderStyle = FormBorderStyle.None;
        ShowInTaskbar = false;
        TopMost = true;
        StartPosition = FormStartPosition.Manual;
        Location = screenLocation;
        ClientSize = image.Size;
        BackgroundImage = image;
        BackgroundImageLayout = ImageLayout.None;
        DoubleBuffered = true;
        Cursor = Cursors.SizeAll;
        KeyPreview = true;

        var menu = new ContextMenuStrip();
        menu.Items.Add("保存图片(&S)...", null, (_, _) => SaveImage());
        menu.Items.Add("复制(&C)", null, (_, _) => CopyImage());
        menu.Items.Add("隐藏(&H)", null, (_, _) => Hide());
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add("关闭(&X)", null, (_, _) => Close());
        ContextMenuStrip = menu;
    }

    protected override void OnMouseDown(MouseEventArgs e)
    {
        base.OnMouseDown(e);
        if (e.Button == MouseButtons.Left)
        {
            _dragging = true;
            _dragOffset = e.Location;
        }
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        base.OnMouseMove(e);
        if (_dragging && e.Button == MouseButtons.Left)
        {
            var screen = PointToScreen(e.Location);
            Location = new Point(screen.X - _dragOffset.X, screen.Y - _dragOffset.Y);
        }
    }

    protected override void OnMouseUp(MouseEventArgs e)
    {
        base.OnMouseUp(e);
        _dragging = false;
    }

    protected override void OnMouseDoubleClick(MouseEventArgs e)
    {
        base.OnMouseDoubleClick(e);
        if (e.Button == MouseButtons.Left)
            Close();
    }

    protected override void OnKeyDown(KeyEventArgs e)
    {
        base.OnKeyDown(e);
        if (e.KeyCode == Keys.Escape)
            Close();
        else if (e.Control && e.KeyCode == Keys.C)
            CopyImage();
        else if (e.Control && e.KeyCode == Keys.S)
            SaveImage();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        base.OnPaint(e);
        using var pen = new Pen(Color.FromArgb(160, 0, 0, 0));
        e.Graphics.DrawRectangle(pen, 0, 0, Width - 1, Height - 1);
    }

    void CopyImage()
    {
        Clipboard.SetImage(_image);
    }

    void SaveImage()
    {
        using var dialog = new SaveFileDialog
        {
            Title = "保存截图",
            Filter = "PNG 图片|*.png|JPEG 图片|*.jpg|BMP 图片|*.bmp",
            FileName = $"ScreenCapPlus_{DateTime.Now:yyyyMMdd_HHmmss}",
            DefaultExt = "png",
            AddExtension = true
        };

        if (dialog.ShowDialog(this) != DialogResult.OK)
            return;

        var format = Path.GetExtension(dialog.FileName).ToLowerInvariant() switch
        {
            ".jpg" or ".jpeg" => System.Drawing.Imaging.ImageFormat.Jpeg,
            ".bmp" => System.Drawing.Imaging.ImageFormat.Bmp,
            _ => System.Drawing.Imaging.ImageFormat.Png
        };
        _image.Save(dialog.FileName, format);
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing)
        {
            BackgroundImage = null;
            _image.Dispose();
        }
        base.Dispose(disposing);
    }
}
