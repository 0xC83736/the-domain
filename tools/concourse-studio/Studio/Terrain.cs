namespace ConcourseStudio;
public record WorldSpec(string Name, int Seed, double WidthKm, double ElevationM, int Style, int Resolution = 256);
public static class Terrain
{
    // Integer hash is stable across processes; coordinates are in world metres.
    static double Hash(int x, int y, int seed)
    {
        unchecked { uint h=(uint)seed ^ ((uint)x*374761393u) ^ ((uint)y*668265263u); h=(h^(h>>13))*1274126177u; return ((h^(h>>16))/4294967295.0)*2-1; }
    }
    static double Smooth(double t) => t*t*(3-2*t);
    static double Noise(double x,double y,int seed)
    {
        int ix=(int)Math.Floor(x), iy=(int)Math.Floor(y); double u=Smooth(x-ix), v=Smooth(y-iy);
        double a=Hash(ix,iy,seed)*(1-u)+Hash(ix+1,iy,seed)*u;
        double b=Hash(ix,iy+1,seed)*(1-u)+Hash(ix+1,iy+1,seed)*u; return a*(1-v)+b*v;
    }
    static double Fbm(double x,double y,int seed)
    {
        double sum=0, amp=0.55, norm=0;
        for(int i=0;i<5;i++){sum+=amp*Noise(x,y,unchecked(seed+i*1013)); norm+=amp; x*=2.03;y*=2.03;amp*=0.5;} return sum/norm;
    }
    public static float Height(double x,double y,WorldSpec s)
    {
        double n=Fbm(x/1100,y/1100,s.Seed), h;
        if(s.Style==0){double warp=Noise(x/1800,y/1800,s.Seed+17)*0.7; double cut=Math.Abs(Noise(x/850+warp,y/850,s.Seed+31)); h=0.20+0.50*cut+0.30*n;}
        else if(s.Style==1){double ridge=1-Math.Abs(n); h=0.12+0.78*ridge*ridge+0.10*Noise(x/320,y/320,s.Seed+4);}
        else h=0.5+0.40*n;
        return (float)(Math.Clamp(h,0,1)*s.ElevationM);
    }
    public static float[] Generate(WorldSpec s)
    {
        int n=s.Resolution; var data=new float[n*n]; double step=s.WidthKm*1000/(n-1);
        Parallel.For(0,n,y=>{for(int x=0;x<n;x++) data[y*n+x]=Height(x*step,y*step,s);}); return data;
    }
    public static byte[] Shade(float[] h,WorldSpec s)
    {
        int n=s.Resolution; var pixels=new byte[n*n*4]; double step=s.WidthKm*1000/(n-1);
        for(int y=0;y<n;y++) for(int x=0;x<n;x++){
            int i=y*n+x; double dx=(h[y*n+Math.Min(x+1,n-1)]-h[y*n+Math.Max(x-1,0)])/(2*step);
            double dy=(h[Math.Min(y+1,n-1)*n+x]-h[Math.Max(y-1,0)*n+x])/(2*step);
            double light=Math.Clamp(0.82-0.7*dx-0.9*dy,0.35,1.25), t=h[i]/s.ElevationM;
            int r,g,b;
            if(s.Style==0){r=(int)(80+125*t);g=(int)(64+100*t);b=(int)(78+100*t);}
            else {r=(int)(75+145*t);g=(int)(98+125*t);b=(int)(83+130*t);}
            pixels[4*i]=(byte)Math.Clamp(b*light,0,255);pixels[4*i+1]=(byte)Math.Clamp(g*light,0,255);pixels[4*i+2]=(byte)Math.Clamp(r*light,0,255);pixels[4*i+3]=255;
        } return pixels;
    }
}
