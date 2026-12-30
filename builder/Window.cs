using System;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Threading.Tasks;
using System.Windows.Forms;

internal sealed class BuilderWindow : Form {
    static readonly Color Ink = Color.FromArgb(13,24,37);
    static readonly Color Card = Color.FromArgb(24,40,56);
    static readonly Color Gold = Color.FromArgb(255,199,107);
    static readonly Color Paper = Color.FromArgb(244,244,235);
    static readonly Color Dim = Color.FromArgb(171,193,205);
    static readonly Color Green = Color.FromArgb(120,225,202);
    readonly Button primary, browse, folder;
    readonly Label heading, note, selection, type, status, percent, hint;
    readonly ToolTip tips = new ToolTip();
    readonly Panel bar, progress;
    readonly float unit;
    string image;
    Builder running;
    bool ready;

    int U(int x) { return (int)Math.Round(x*unit); }
    Rectangle Box(int x,int y,int w,int h) { return new Rectangle(U(x),U(y),U(w),U(h)); }
    Font Face(int pixels,bool bold) {
        return new Font("Segoe UI",pixels*unit,bold ? FontStyle.Bold : FontStyle.Regular,GraphicsUnit.Pixel);
    }

    Label TextLine(string text,int x,int y,int width,int height,int size,Color color,bool bold=false) {
        var line = new Label { Text=text, Bounds=Box(x,y,width,height), Font=Face(size,bold),
            BackColor=Ink, ForeColor=color, UseMnemonic=false, AutoEllipsis=true,
            TextAlign=ContentAlignment.MiddleLeft };
        Controls.Add(line);
        return line;
    }

    Button ActionButton(string text,int x,int y,int width,int height,bool highlighted,EventHandler click) {
        var button = new Button { Text=text, Bounds=Box(x,y,width,height), Cursor=Cursors.Hand,
            Font=Face(15,true), BackColor=highlighted ? Gold : Card, ForeColor=highlighted ? Ink : Paper,
            FlatStyle=FlatStyle.Flat, UseVisualStyleBackColor=false };
        button.FlatAppearance.BorderColor=Color.FromArgb(61,86,104);
        button.FlatAppearance.BorderSize=highlighted ? 0 : 1;
        button.FlatAppearance.MouseOverBackColor=highlighted ? Color.FromArgb(255,215,149) : Color.FromArgb(44,66,85);
        button.Click+=click;
        Controls.Add(button);
        return button;
    }

    internal BuilderWindow(string initial) {
        Text="Dark Savior: Parallels";
        StartPosition=FormStartPosition.CenterScreen;
        FormBorderStyle=FormBorderStyle.FixedSingle;
        MaximizeBox=false;
        AutoScaleMode=AutoScaleMode.None;
        using (var graphics=CreateGraphics()) unit=Math.Max(1,graphics.DpiX/96f);
        ClientSize=new Size(U(752),U(524));
        BackColor=Ink;
        DoubleBuffered=true;
        AllowDrop=true;
        DragEnter+=delegate(object s,DragEventArgs e) {
            if (running==null && e.Data.GetDataPresent(DataFormats.FileDrop)) e.Effect=DragDropEffects.Copy;
        };
        DragDrop+=delegate(object s,DragEventArgs e) {
            var files=e.Data.GetData(DataFormats.FileDrop) as string[];
            if (running==null && files!=null && files.Length>0) SelectImage(files[0]);
        };
        heading=TextLine("Build your PC game",33,159,685,37,24,Paper,true);
        note=TextLine("Choose your US disc image. Keep both BIN tracks beside the CUE for CD audio.",
                      34,198,687,26,15,Dim);
        selection=TextLine("Drop a CUE, ISO or BIN here",35,245,500,32,16,Paper,true);
        type=TextLine("Dark Savior (USA)   /   MK-81304   /   V1.000",35,277,500,25,13,Dim);
        selection.BackColor=type.BackColor=Card;
        selection.Padding=type.Padding=new Padding(U(16),0,0,0);
        selection.Cursor=type.Cursor=Cursors.Hand;
        selection.Click+=Choose;
        type.Click+=Choose;
        browse=ActionButton("Browse…",555,251,144,44,false,Choose);
        status=TextLine("",34,326,619,47,15,Paper);
        percent=TextLine("",653,326,66,47,15,Gold,true);
        percent.TextAlign=ContentAlignment.MiddleRight;
        bar=new Panel { Bounds=Box(36,379,680,5), BackColor=Color.FromArgb(49,70,90) };
        progress=new Panel { Width=0,Height=bar.Height,BackColor=Gold };
        bar.Controls.Add(progress);
        Controls.Add(bar);
        hint=TextLine("",34,390,687,34,13,Dim);
        folder=ActionButton("Open folder",35,449,157,46,false,OpenFolder);
        primary=ActionButton("Select disc",493,449,223,46,true,Primary);
        AcceptButton=primary;
        ResetScreen();
        if (!String.IsNullOrEmpty(initial)) SelectImage(initial);
        else if (Builder.HasPlayer) {
            string disc=Path.Combine(Builder.PC,"disc.txt");
            if (File.Exists(disc)) {
                try { SelectImage(File.ReadAllText(disc).Trim()); } catch (IOException) {}
            }
            if (File.Exists(image)) {
                if (Builder.IsCurrent()) Complete("Your local player is ready.");
                else {
                    heading.Text="Update your PC game";
                    status.Text="Build again to update or repair the player. Your saves and settings stay in place.";
                    primary.Text="Update game";
                }
            }
        }
        FormClosing+=delegate(object sender,FormClosingEventArgs e) {
            if (running!=null && e.CloseReason==CloseReason.UserClosing) { e.Cancel=true; CancelBuild(); }
        };
    }

    void ResetScreen() {
        ready=false;
        heading.Text="Build your PC game";
        note.Text="Choose your US disc image. Keep both BIN tracks beside the CUE for CD audio.";
        primary.Text=String.IsNullOrEmpty(image) ? "Select disc" : "Build game";
        primary.Enabled=true;
        folder.Visible=Builder.HasPlayer;
        folder.Text="Open folder";
        browse.Enabled=true;
        browse.Text="Browse…";
        status.ForeColor=Paper;
        status.Text="First build downloads about 293 MB of portable tools. Allow 2 GB of free space.";
        hint.Text="The game stays on this PC. Keep the disc files in place after building.";
        percent.Text="";
        progress.Width=0;
        progress.BackColor=Gold;
        bar.Visible=false;
    }

    void Choose(object sender, EventArgs args) {
        if (running!=null) return;
        using (var dialog=new OpenFileDialog { Title="Choose Dark Savior (USA)",
            Filter="Saturn disc (*.cue, *.iso, *.bin)|*.cue;*.iso;*.bin|CUE sheet with tracks|*.cue|Data image|*.iso;*.bin",
            CheckFileExists=true,RestoreDirectory=true }) {
            if (dialog.ShowDialog(this)==DialogResult.OK) SelectImage(dialog.FileName);
        }
    }

    void SelectImage(string path) {
        image=path;
        ResetScreen();
        selection.Text=Path.GetFileName(path);
        tips.SetToolTip(selection,path);
        type.Text=String.Equals(Path.GetExtension(path),".cue",StringComparison.OrdinalIgnoreCase)
            ? "CUE sheet   /   Both tracks will be checked" : "Data only   /   No CD audio track";
        if (!File.Exists(image)) Fail("The file is missing. Browse to the new location of your disc.");
    }

    void OpenFolder(object sender,EventArgs args) {
        try {
            string path=folder.Text=="Open build log" ? Builder.Log : Builder.PC;
            Process.Start(new ProcessStartInfo(path) {UseShellExecute=true});
        } catch (Exception ex) { Fail(ex.Message); }
    }

    void Complete(string message) {
        ready=true;
        heading.Text="Ready to play";
        type.Text="Dark Savior (USA)   /   MK-81304   /   Keep the disc files in place";
        note.Text="Your game is in the PC folder. Open DarkSavior.exe there any time.";
        primary.Text="Play game";
        primary.Enabled=true;
        browse.Text="Change disc";
        browse.Enabled=true;
        folder.Text="Open folder";
        folder.Visible=true;
        bar.Visible=true;
        progress.Width=bar.Width;
        progress.BackColor=Green;
        percent.Text="100%";
        status.Text=message;
        status.ForeColor=Green;
        hint.Text="Press Enter to start, Z to confirm and F1 for controls, video and save states.";
    }

    void Fail(string message) {
        ready=false;
        bool wrong=message.StartsWith("wrong-input game ");
        status.Text=wrong ? message.Substring(17) : message;
        tips.SetToolTip(status,status.Text);
        status.ForeColor=Color.FromArgb(255,165,134);
        heading.Text="Setup needs attention";
        note.Text="Your existing saves and settings are preserved.";
        browse.Enabled=true;
        folder.Visible=File.Exists(Builder.Log);
        folder.Text="Open build log";
        primary.Enabled=true;
        if (wrong || !File.Exists(image)) image=null;
        primary.Text=image==null ? "Select disc" : "Try again";
        hint.Text="You can try another file or retry the build in this folder.";
        bar.Visible=false;
        percent.Text="";
    }

    void CancelBuild() {
        if (!primary.Enabled) return;
        running.Cancel();
        primary.Enabled=false;
        status.Text="Stopping after the current step…";
    }

    void UpdateProgress(double amount,string message) {
        if (running==null || !primary.Enabled) return;
        int value=(int)Math.Round(100*Math.Max(0,Math.Min(1,amount)));
        progress.Width=bar.Width*value/100;
        percent.Text=value+"%";
        status.Text=message;
        if (amount>=.99) primary.Enabled=false;
    }

    async void Primary(object sender,EventArgs args) {
        if (running!=null) { CancelBuild(); return; }
        if (ready) {
            try { Builder.Play(null,new string[0]).Dispose(); Close(); }
            catch (Exception ex) { Fail(ex.Message); }
            return;
        }
        if (String.IsNullOrEmpty(image)) { Choose(sender,args); return; }
        ResetScreen();
        heading.Text="Building your game";
        note.Text="This can take a few minutes. You can minimise this window.";
        browse.Enabled=false;
        bar.Visible=true;
        primary.Text="Cancel";
        folder.Visible=false;
        string last="";
        running=new Builder((part,line)=>{
            last=line;
            BeginInvoke(new Action(()=>UpdateProgress(part,line)));
        });
        int result=await Task.Run(()=>running.Prepare(image));
        string error=running.Error;
        running=null;
        if (result==0) Complete(last);
        else if (result==3) { ResetScreen(); status.Text="Build cancelled. Choose Build game to try again."; }
        else Fail(error);
    }

    // Draw an original harbour at dusk. No game art is needed for setup.
    protected override void OnPaint(PaintEventArgs e) {
        base.OnPaint(e);
        var g=e.Graphics;
        g.ScaleTransform(unit,unit);
        g.SmoothingMode=SmoothingMode.AntiAlias;
        using (var card=new SolidBrush(Card)) g.FillRectangle(card,35,235,681,77);
        using (var rule=new Pen(Color.FromArgb(47,68,86))) {
            g.DrawRectangle(rule,35,235,681,77);
            g.DrawLine(rule,35,431,716,431);
        }
        g.SetClip(new Rectangle(0,0,752,139));
        using (var sky=new LinearGradientBrush(new Rectangle(0,0,752,125),Color.FromArgb(22,44,73),Color.FromArgb(237,145,95),90f))
            g.FillRectangle(sky,0,0,752,124);
        using (var sun=new SolidBrush(Color.FromArgb(255,217,142))) g.FillEllipse(sun,551,30,71,71);
        using (var far=new SolidBrush(Color.FromArgb(132,92,102))) {
            g.FillPolygon(far,new Point[] {new Point(285,110),new Point(400,49),new Point(438,63),new Point(487,72),
                new Point(517,88),new Point(545,80),new Point(563,86),new Point(609,72),new Point(661,51),new Point(752,23),new Point(752,118)});
        }
        using (var ridge=new SolidBrush(Color.FromArgb(55,61,82))) {
            g.FillPolygon(ridge,new Point[] {new Point(270,108),new Point(350,28),new Point(436,74),new Point(469,73),
                new Point(510,92),new Point(543,100),new Point(585,108),new Point(687,58),new Point(711,62),new Point(752,38),new Point(752,113)});
        }
        using (var sea=new SolidBrush(Color.FromArgb(39,69,87))) g.FillRectangle(sea,0,106,752,35);
        using (var ink=new SolidBrush(Ink)) {
            g.FillPolygon(ink,new Point[] {new Point(613,109),new Point(647,93),new Point(689,89),new Point(718,77),new Point(752,81),new Point(752,110)});
            g.FillPolygon(ink,new Point[] {new Point(657,94),new Point(661,41),new Point(670,41),new Point(677,94)});
            g.FillRectangle(ink,656,38,19,5);
            g.FillRectangle(ink,659,28,13,10);
            g.FillPolygon(ink,new Point[] {new Point(655,28),new Point(665,18),new Point(676,28)});
        }
        using (var light=new SolidBrush(Gold)) g.FillRectangle(light,661,30,8,6);
        var random=new Random(11);
        using (var ripple=new Pen(Color.FromArgb(107,255,195,136),1.4f)) {
            for (int i=0;i<45;i++) {
                int x=random.Next(549,620),y=random.Next(108,139);
                g.DrawLine(ripple,x,y,x+random.Next(4,17),y);
            }
        }
        using (var shade=new LinearGradientBrush(new Rectangle(0,0,550,140),Ink,Color.FromArgb(0,Ink),0f)) {
            shade.Blend=new Blend { Factors=new float[]{0,0.125f,1},Positions=new float[]{0,.52f,1} };
            g.FillRectangle(shade,0,0,549,140);
        }
        using (var f=Face(36,true)) using (var b=new SolidBrush(Paper)) g.DrawString("DARK SAVIOR",f,b,30,27);
        using (var f=Face(16,true)) using (var b=new SolidBrush(Gold)) {
            g.DrawString("P A R A L L E L S",f,b,35,78);
            g.FillPolygon(b,new Point[]{new Point(200,82),new Point(205,88),new Point(200,94),new Point(195,88)});
            g.FillRectangle(b,214,88,72,1);
        }
        using (var line=new Pen(Gold)) g.DrawLine(line,0,138,752,138);
    }
}
