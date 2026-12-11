using System.Runtime.InteropServices;

namespace ScreenCapPlus;

static class AppIcon
{
    [DllImport("user32.dll", SetLastError = true)]
    static extern bool DestroyIcon(IntPtr hIcon);

    public static Icon Create()
    {
        using var bmp = new Bitmap(32, 32);
        using (var g = Graphics.FromImage(bmp))
        {
            g.Clear(Color.Transparent);
            g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;

            using (var brush = new SolidBrush(Color.FromArgb(40, 40, 40)))
                g.FillEllipse(brush, 4, 4, 18, 18);
            using (var pen = new Pen(Color.FromArgb(230, 230, 230), 2.5f))
                g.DrawEllipse(pen, 4, 4, 18, 18);
            using (var pen = new Pen(Color.FromArgb(230, 230, 230), 3f))
            {
                pen.StartCap = System.Drawing.Drawing2D.LineCap.Round;
                pen.EndCap = System.Drawing.Drawing2D.LineCap.Round;
                g.DrawLine(pen, 19, 19, 27, 27);
            }
        }

        var handle = bmp.GetHicon();
        try
        {
            using var temp = Icon.FromHandle(handle);
            return (Icon)temp.Clone();
        }
        finally
        {
            DestroyIcon(handle);
        }
    }
}
