using System.Text;
namespace FlowDesk;

class Inspector : Border
{
    readonly TextBlock name = Label("", "Ink", 16, true), details = Label("", "Sub", 12);
    readonly ContentControl view = new() { HorizontalContentAlignment = HorizontalAlignment.Stretch, VerticalContentAlignment = VerticalAlignment.Stretch };
    CancellationTokenSource? work;
    Entry? shown;
    int selected = -1;
    internal object Content => view.Content;
    public Inspector(Action close)
    {
        Width = 275; CornerRadius = new(12); Padding = new(15); Margin = new(7, 3, 0, 3); this.Paint("Card");
        var body = new DockPanel(); Child = body;
        var head = body.Add(new DockPanel { Margin = new(0, 0, 0, 15) });
        head.Add(Btn("\uE711", "", close, "关闭预览  Esc"), Dock.Right);
        head.Add(Label("文件预览", "Ink", 15, true));
        name.TextWrapping = TextWrapping.Wrap; name.MaxHeight = 68; name.TextTrimming = TextTrimming.CharacterEllipsis;
        details.TextWrapping = TextWrapping.Wrap; details.LineHeight = 24;
        details.Margin = new(0, 8, 0, 0); name.Margin = new(0, 14, 0, 0);
        body.Add(details, Dock.Bottom); body.Add(name, Dock.Bottom);
        body.Add(Box(view, "Base", 9, 8));
    }
    internal async void Display(Entry? item, int count)
    {
        if (shown == item && selected == count) return;
        shown = item; selected = count; work?.Cancel(); work = new(); var token = work.Token;
        if (view.Content is IDisposable resource) resource.Dispose();
        name.Text = ""; details.Text = "";
        void Message(string message)
        {
            var t = Label(message, "Sub"); t.TextWrapping = TextWrapping.Wrap; t.TextAlignment = TextAlignment.Center;
            view.Content = t;
        }
        if (count != 1 || item == null) { Message(count == 0 ? "选择一个文件查看内容" : $"已选择 {count} 项"); return; }
        name.Text = item.Name; name.ToolTip = item.Path;
        string type = item.Folder ? "文件夹" : Path.GetExtension(item.Name).TrimStart('.').ToUpperInvariant();
        details.Text = $"{type}    {item.Size}\n修改于  {item.Modified:yyyy-MM-dd HH:mm}";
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
                var bitmap = await Pictures.Get(item, false, token, (w, h) => details.Text = $"{type}    ·    {w} × {h}    ·    {item.Size}\n修改于  {item.Modified:yyyy-MM-dd HH:mm}");
                if (token.IsCancellationRequested) return;
                var panel = new DockPanel();
                var controls = Row(); controls.HorizontalAlignment = HorizontalAlignment.Center;
                panel.Add(controls, Dock.Bottom);
                var picture = new Image { Source = bitmap, Stretch = Stretch.Uniform, Cursor = Cursors.Hand };
                RenderOptions.SetBitmapScalingMode(picture, BitmapScalingMode.HighQuality);
                var viewport = new ScrollViewer { Content = picture, HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled, VerticalScrollBarVisibility = ScrollBarVisibility.Disabled };
                panel.Add(viewport);
                double factor = 1;
                var percent = Btn("", "适应", () => { }, "恢复适应窗口", "Accent");
                percent.Click += (_, _) => Zoom(1);
                void Zoom(double next)
                {
                    factor = Math.Clamp(next, 1, 8);
                    var mode = factor == 1 ? ScrollBarVisibility.Disabled : ScrollBarVisibility.Auto;
                    viewport.HorizontalScrollBarVisibility = mode; viewport.VerticalScrollBarVisibility = mode;
                    double scale = Math.Min(viewport.ActualWidth / bitmap.PixelWidth, viewport.ActualHeight / bitmap.PixelHeight);
                    picture.Width = factor == 1 ? double.NaN : bitmap.PixelWidth * scale * factor;
                    picture.Height = factor == 1 ? double.NaN : bitmap.PixelHeight * scale * factor;
                    percent.Content = Label(factor == 1 ? "适应" : $"{factor:0.#}×", "Accent");
                    viewport.Dispatcher.InvokeAsync(() =>
                    {
                        viewport.ScrollToHorizontalOffset(viewport.ScrollableWidth / 2);
                        viewport.ScrollToVerticalOffset(viewport.ScrollableHeight / 2);
                    }, System.Windows.Threading.DispatcherPriority.Loaded);
                }
                controls.Children.Add(Btn("\uE738", "", () => Zoom(factor / 2), "缩小"));
                controls.Children.Add(percent);
                controls.Children.Add(Btn("\uE710", "", () => Zoom(factor * 2), "放大"));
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
            else Message("暂不支持此格式的内容预览");
        }
        catch (OperationCanceledException) { }
        catch (Exception) { if (!token.IsCancellationRequested) Message("无法读取预览，请检查文件或解码器"); }
    }
}
