using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Media3D;
using System.Windows.Media.Imaging;
namespace ConcourseStudio;

// WPF's built-in 3D renderer: one indexed mesh, no external graphics package.
public sealed class TerrainViewport : Viewport3D
{
    readonly PerspectiveCamera camera = new();
    readonly Model3DGroup scene = new();
    double yaw=35, pitch=48, distance=2.1;
    Point3D target=new(0,0,0);
    Point last; MouseButton? drag;
    public TerrainViewport(){
        ClipToBounds=true; Camera=camera; camera.FieldOfView=45; camera.NearPlaneDistance=0.01; camera.FarPlaneDistance=100;
        scene.Children.Add(new AmbientLight(Color.FromRgb(145,145,145)));
        scene.Children.Add(new DirectionalLight(Colors.White,new Vector3D(-1,-2,-1)));
        Children.Add(new ModelVisual3D{Content=scene}); UpdateCamera();
        Focusable=true;
        MouseDown+=Down; MouseMove+=Move; MouseUp+=Up; LostMouseCapture+=(_,_)=>drag=null;
        MouseWheel+=(_,e)=>{distance=Math.Clamp(distance*Math.Pow(0.85,e.Delta/120.0),0.25,20);UpdateCamera();e.Handled=true;};
    }
    public void SetTerrain(float[] h, WorldSpec s, byte[] pixels){
        int n=s.Resolution; double width=s.WidthKm*1000, scale=1/width;
        var mesh=new MeshGeometry3D(); var positions=new Point3DCollection(n*n); var uv=new PointCollection(n*n); var indices=new Int32Collection((n-1)*(n-1)*6);
        for(int y=0;y<n;y++) for(int x=0;x<n;x++){
            positions.Add(new Point3D(x/(double)(n-1)-0.5,h[y*n+x]*scale,y/(double)(n-1)-0.5));
            uv.Add(new Point((x+0.5)/n,(y+0.5)/n));
        }
        for(int y=0;y<n-1;y++) for(int x=0;x<n-1;x++){
            int a=y*n+x,b=a+1,c=a+n,d=c+1;
            indices.Add(a);indices.Add(c);indices.Add(b);indices.Add(b);indices.Add(c);indices.Add(d);
        }
        mesh.Positions=positions;mesh.TextureCoordinates=uv;mesh.TriangleIndices=indices;
        var bmp=BitmapSource.Create(n,n,96,96,PixelFormats.Bgra32,null,pixels,n*4);bmp.Freeze();
        var brush=new ImageBrush(bmp){Stretch=Stretch.Fill};brush.Freeze();
        var material=new DiffuseMaterial(brush); var model=new GeometryModel3D(mesh,material){BackMaterial=material};
        if(scene.Children.Count>2)scene.Children.RemoveAt(2);scene.Children.Add(model);
        target=new Point3D(0,h.Average()*scale,0);Reset();
    }
    public void Clear(){if(scene.Children.Count>2)scene.Children.RemoveAt(2);target=new Point3D();Reset();}
    public void Reset(){yaw=35;pitch=48;distance=2.1;UpdateCamera();}
    public void Top(){yaw=0;pitch=89;distance=2.1;UpdateCamera();}
    void UpdateCamera(){double a=yaw*Math.PI/180,b=pitch*Math.PI/180;
        var offset=new Vector3D(distance*Math.Cos(b)*Math.Sin(a),distance*Math.Sin(b),distance*Math.Cos(b)*Math.Cos(a));
        camera.Position=target+offset;camera.LookDirection=-offset;camera.UpDirection=new Vector3D(0,1,0);
    }
    void Down(object sender,MouseButtonEventArgs e){if(e.ChangedButton!=MouseButton.Left&&e.ChangedButton!=MouseButton.Middle&&e.ChangedButton!=MouseButton.Right)return;
        drag=e.ChangedButton;last=e.GetPosition(this);CaptureMouse();Focus();e.Handled=true;}
    void Up(object sender,MouseButtonEventArgs e){if(drag==e.ChangedButton){drag=null;ReleaseMouseCapture();e.Handled=true;}}
    void Move(object sender,MouseEventArgs e){if(drag==null)return;var p=e.GetPosition(this);double dx=p.X-last.X,dy=p.Y-last.Y;last=p;
        if(drag==MouseButton.Left){yaw-=dx*0.35;pitch=Math.Clamp(pitch+dy*0.35,5,89);}
        else {var forward=camera.LookDirection;forward.Normalize();var right=Vector3D.CrossProduct(forward,new Vector3D(0,1,0));right.Normalize();var up=Vector3D.CrossProduct(right,forward);up.Normalize();target+=(-dx*right+dy*up)*(distance*0.0015);}
        UpdateCamera();e.Handled=true;
    }
}
