using System.Text;
namespace FlowDesk;

class Inspector : Border
{
    readonly TextBlock name = Label("", "Ink", 13, true), meta = Label("", "Sub", 12), modified = Label("", "Muted", 12);
    readonly StackPanel metaBlock = new() { Margin = new Thickness(0, 12, 0, 0) };
    readonly ContentControl view = new() { HorizontalContentAlignment = HorizontalAlignment.Stretch, VerticalContentAlignment = VerticalAlignment.Stretch };
    CancellationTokenSource? work;
    Entry? shown;
    int selected = -1;
    internal object Content => view.Content;
    public Inspector(Action close)
    {
        Width = 280; CornerRadius = new(10); Padding = new(14); Margin = new(4); BorderThickness = new(1); SnapsToDevicePixels = true;
        this.Paint("Card").Paint("Line", BorderBrushProperty);
        var body = new DockPanel(); Child = body;

        var head = body.Add(new DockPanel { Margin = new(0, 0, 0, 10) });
        var closeBtn = Btn("\uE711", "", close, "关闭预览  Esc", "Muted"); closeBtn.Padding = new Thickness(6, 4, 6, 4); closeBtn.MinHeight = 24;
        head.Add(closeBtn, Dock.Right);
        head.Add(Label("预览", "Sub", 12, true));

        name.TextWrapping = TextWrapping.Wrap; name.MaxHeight = 44; name.TextTrimming = TextTrimming.CharacterEllipsis;
        meta.Margin = new Thickness(0, 5, 0, 0);
        modified.Margin = new Thickness(0, 3, 0, 0);
        metaBlock.Children.Add(name);
        metaBlock.Children.Add(meta);
        metaBlock.Children.Add(modified);
        body.Add(metaBlock, Dock.Bottom);
        body.Add(Box(view, "Surface", 8, 10));
    }
    internal async void Display(Entry? item, int count)
    {
        if (shown == item && selected == count) return;
        shown = item; selected = count; work?.Cancel(); work = new(); var token = work.Token;
        if (view.Content is IDisposable resource) resource.Dispose();
        name.Text = ""; meta.Text = ""; modified.Text = "";
        metaBlock.Visibility = Visibility.Collapsed;
        void Message(string message)
        {
            var t = Label(message, "Muted"); t.TextWrapping = TextWrapping.Wrap; t.TextAlignment = TextAlignment.Center;
            view.Content = t;
        }
        if (count != 1 || item == null) { Message(count == 0 ? "选择一个文件预览" : $"已选择 {count} 项"); return; }
        metaBlock.Visibility = Visibility.Visible;
        name.Text = item.Name; name.ToolTip = item.Path;
        string type = item.Folder ? "文件夹" : Path.GetExtension(item.Name).TrimStart('.').ToUpperInvariant();
        meta.Text = item.Folder ? "文件夹" : $"{(type == "" ? "文件" : type)}  ·  {item.Size}";
        modified.Text = $"{item.Modified:yyyy-MM-dd HH:mm}";
        if (item.Folder) { Message("文件夹"); return; }
        Message("读取中…");
        try
        {
            if (type == "PDF" || MediaFrames.Video(item) || OfficePreview.Supports(type))
            {
                await Task.Delay(160, token);
                if (token.IsCancellationRequested) return;
                if (type == "PDF") view.Content = new PdfView(item.Path, token);
                else if (MediaFrames.Video(item)) view.Content = new MovieView(item, token);
                else view.Content = new OfficePreview(item.Path, type, token);
            }
            else if (Pictures.Supports(item))
            {
                var bitmap = await Pictures.Get(item, false, token, (w, h) => meta.Text = $"{type}  ·  {w} × {h}  ·  {item.Size}");
                if (token.IsCancellationRequested) return;
                var panel = new DockPanel();
                var controls = Row(); controls.HorizontalAlignment = HorizontalAlignment.Center; controls.Margin = new Thickness(0, 8, 0, 0);
                panel.Add(controls, Dock.Bottom);
                var picture = new Image { Source = bitmap, Stretch = Stretch.Uniform, Cursor = Cursors.Hand };
                RenderOptions.SetBitmapScalingMode(picture, BitmapScalingMode.HighQuality);
                picture.SizeChanged += (_, _) =>
                {
                    if (picture.ActualWidth > 0 && picture.ActualHeight > 0)
                        picture.Clip = new RectangleGeometry(new Rect(0, 0, picture.ActualWidth, picture.ActualHeight), 6, 6);
                };
                var viewport = new ScrollViewer { Content = picture, HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled, VerticalScrollBarVisibility = ScrollBarVisibility.Disabled };
                panel.Add(viewport);
                double factor = 1;
                var percent = Btn("", "适应", () => { }, "恢复适应窗口", "Sub");
                percent.MinHeight = 24; percent.Padding = new Thickness(8, 2, 8, 2);
                percent.Click += (_, _) => Zoom(1);
                void Zoom(double next)
                {
                    factor = Math.Clamp(next, 1, 8);
                    var mode = factor == 1 ? ScrollBarVisibility.Disabled : ScrollBarVisibility.Auto;
                    viewport.HorizontalScrollBarVisibility = mode; viewport.VerticalScrollBarVisibility = mode;
                    double scale = Math.Min(viewport.ActualWidth / bitmap.PixelWidth, viewport.ActualHeight / bitmap.PixelHeight);
                    picture.Width = factor == 1 ? double.NaN : bitmap.PixelWidth * scale * factor;
                    picture.Height = factor == 1 ? double.NaN : bitmap.PixelHeight * scale * factor;
                    percent.Content = Label(factor == 1 ? "适应" : $"{factor:0.#}×", "Sub", 12);
                    viewport.Dispatcher.InvokeAsync(() =>
                    {
                        viewport.ScrollToHorizontalOffset(viewport.ScrollableWidth / 2);
                        viewport.ScrollToVerticalOffset(viewport.ScrollableHeight / 2);
                    }, System.Windows.Threading.DispatcherPriority.Loaded);
                }
                var outBtn = Btn("\uE738", "", () => Zoom(factor / 2), "缩小", "Muted"); outBtn.MinHeight = 24; outBtn.Padding = new Thickness(7, 2, 7, 2);
                var inBtn = Btn("\uE710", "", () => Zoom(factor * 2), "放大", "Muted"); inBtn.MinHeight = 24; inBtn.Padding = new Thickness(7, 2, 7, 2);
                controls.Children.Add(outBtn);
                controls.Children.Add(percent);
                controls.Children.Add(inBtn);
                picture.MouseLeftButtonDown += (_, e) => { if (e.ClickCount == 2) Zoom(factor == 1 ? 2 : 1); };
                view.Content = panel;
            }
            else if (type is "TXT" or "MD" or "JSON" or "CSV" or "XML" or "YAML" or "YML" or "LOG" or "INI" or "CS" or "CPP" or "C" or "H" or "PY" or "JS" or "TS" or "HTML" or "CSS" or "PS1" or "XAML" or "SQL" or "TOML")
            {
                await Task.Delay(100, token);
                var text = await Task.Run(() =>
                {
                    using var stream = Pictures.Read(item.Path);
                    using var reader = new StreamReader(stream, Encoding.UTF8, true);
                    char[] chars = new char[16385]; int n = reader.ReadBlock(chars, 0, chars.Length);
                    return new string(chars, 0, Math.Min(16384, n)) + (n > 16384 ? "\n… 仅显示前 16,384 个字符" : "");
                }, token);
                if (token.IsCancellationRequested) return;
                view.Content = new TextBox
                {
                    Text = text,
                    IsReadOnly = true,
                    TextWrapping = TextWrapping.Wrap,
                    VerticalContentAlignment = VerticalAlignment.Top,
                    FontFamily = new FontFamily("Cascadia Mono, Consolas, Microsoft YaHei UI"),
                    VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
                    IsUndoEnabled = false
                };
            }
            else Message("暂不支持此格式预览");
        }
        catch (OperationCanceledException) { }
        catch (Exception) { if (!token.IsCancellationRequested) Message("无法读取预览，请检查文件或解码器"); }
    }
}
