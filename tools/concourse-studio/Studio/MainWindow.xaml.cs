using System.IO;
using System.Text.Json;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Microsoft.Win32;
using System.Diagnostics;
using System.Globalization;
namespace ConcourseStudio;
public partial class MainWindow : Window
{
    WorldSpec? generated; float[]? heights; bool busy;
    static readonly JsonSerializerOptions Json = new(){WriteIndented=true};
    public MainWindow(){InitializeComponent();}
    WorldSpec ReadSpec(){
        if(string.IsNullOrWhiteSpace(WorldName.Text)) throw new Exception("Enter a world name.");
        if(!int.TryParse(Seed.Text,out int seed)) throw new Exception("Seed must be a 32-bit integer.");
        if(!double.TryParse(WidthKm.Text,NumberStyles.Float,CultureInfo.InvariantCulture,out double width)||!double.IsFinite(width)||width<0.1||width>100) throw new Exception("Width must be 0.1–100 km (use a decimal point).");
        if(!double.TryParse(Elevation.Text,NumberStyles.Float,CultureInfo.InvariantCulture,out double elev)||!double.IsFinite(elev)||elev<1||elev>10000) throw new Exception("Elevation must be 1–10000 m.");
        return new(WorldName.Text.Trim(),seed,width,elev,Math.Clamp(TerrainStyle.SelectedIndex,0,2));
    }
    void Apply(WorldSpec s){WorldName.Text=s.Name;Seed.Text=s.Seed.ToString();WidthKm.Text=s.WidthKm.ToString(CultureInfo.InvariantCulture);Elevation.Text=s.ElevationM.ToString(CultureInfo.InvariantCulture);TerrainStyle.SelectedIndex=s.Style;}
    void Error(Exception e){Status.Text=e.Message;MessageBox.Show(this,e.Message,"Concourse Studio",MessageBoxButton.OK,MessageBoxImage.Warning);}
    async void Generate(object sender,RoutedEventArgs e){
        if(busy)return;
        try{
            var s=ReadSpec(); busy=true; Status.Text="Generating terrain…";
            var result=await Task.Run(()=>{var h=Terrain.Generate(s);return (h, pixels:Terrain.Shade(h,s));});
            Viewport.SetTerrain(result.h,s,result.pixels);
            heights=result.h;generated=s; Stats.Text=$"{s.Resolution} × {s.Resolution} samples | {s.WidthKm:0.##} km square | {heights.Min():0.0}–{heights.Max():0.0} m | Seed {s.Seed}"; Status.Text="Preview generated. Export uses this generated snapshot.";
        }catch(Exception ex){Error(ex);}finally{busy=false;}
    }
    void Save(object sender,RoutedEventArgs e){try{var s=ReadSpec();var d=new SaveFileDialog{Filter="Concourse world (*.cworld.json)|*.cworld.json",FileName="world.cworld.json"};if(d.ShowDialog(this)==true){File.WriteAllText(d.FileName,JsonSerializer.Serialize(s,Json));Status.Text="Project saved.";}}catch(Exception ex){Error(ex);}}
    void Open(object sender,RoutedEventArgs e){if(busy)return;try{var d=new OpenFileDialog{Filter="Concourse world (*.cworld.json)|*.cworld.json|JSON (*.json)|*.json"};if(d.ShowDialog(this)!=true)return;var s=JsonSerializer.Deserialize<WorldSpec>(File.ReadAllText(d.FileName),Json)??throw new Exception("Invalid project.");if(s.Resolution!=256||s.Style<0||s.Style>2)throw new Exception("Unsupported project settings.");Apply(s);ReadSpec();heights=null;generated=null;Viewport.Clear();Stats.Text="Project loaded. Generate a preview.";Status.Text="Project loaded.";}catch(Exception ex){Error(ex);}}
    void Export(object sender,RoutedEventArgs e){try{
        if(generated==null||heights==null)throw new Exception("Generate a preview first.");
        var s=generated;var d=new SaveFileDialog{Filter="16-bit raw heightfield (*.r16)|*.r16",FileName="terrain.r16"};if(d.ShowDialog(this)!=true)return;
        string meta=Path.ChangeExtension(d.FileName,"json"); if(File.Exists(meta)&&MessageBox.Show(this,"Replace the accompanying metadata JSON?","Export",MessageBoxButton.YesNo)!=MessageBoxResult.Yes)return;
        using(var w=new BinaryWriter(File.Create(d.FileName))) foreach(float h in heights) w.Write((ushort)Math.Clamp((int)Math.Round(h/s.ElevationM*65535),0,65535));
        File.WriteAllText(meta,JsonSerializer.Serialize(new{spec=s,format="unsigned 16-bit little-endian, row-major",origin="top-left; x east, y south",heightScaleM=s.ElevationM,spacingM=s.WidthKm*1000/(s.Resolution-1)},Json));Status.Text="Heightfield and metadata exported.";
    }catch(Exception ex){Error(ex);}}
    void Perspective(object sender,RoutedEventArgs e)=>Viewport.Reset();
    void TopView(object sender,RoutedEventArgs e)=>Viewport.Top();
    void ResetView(object sender,RoutedEventArgs e)=>Viewport.Reset();
    void Legacy(object sender,RoutedEventArgs e){try{
        string dir=Path.Combine(AppContext.BaseDirectory,"Legacy");string bat=Path.Combine(dir,"Launch_Workshop_V8_9.bat");
        if(!File.Exists(bat))throw new Exception("Legacy workshop missing. Run from the extracted package using Launch_Studio_V9_0.bat.");
        Process.Start(new ProcessStartInfo("cmd.exe",$"/c \"\"{bat}\"\""){WorkingDirectory=dir,UseShellExecute=false});Status.Text="Legacy workshop launched (requires Python launcher and Blender).";
    }catch(Exception ex){Error(ex);}}
}
