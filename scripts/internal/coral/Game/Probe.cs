using System;
using System.ComponentModel;
using System.Runtime.Loader;
using Newtonsoft.Json;

public class Probe
{
    // Mirror the pinned NuGetTest. Only the contract annotation differs.
    struct Implicit { public string name; public Implicit() => name = ""; }
    [JsonObject]
    struct Explicit { public string name; public Explicit() => name = ""; }

    public int Run(int mode)
    {
        var owner = AssemblyLoadContext.GetLoadContext(typeof(Probe).Assembly);
        if (!owner.IsCollectible || owner != AssemblyLoadContext.GetLoadContext(typeof(JsonConvert).Assembly)
            || owner != AssemblyLoadContext.GetLoadContext(typeof(Hazel.Entity).Assembly))
            throw new Exception("Generation escaped");
        var a = new VesperPost.Dispatch { Crossing = 7 };
        var b = new VesperPost.Dispatch();
        var c = new CairnRelay.Surveyor();
        if (b.Crossing != 0 || a.Crossing != 7 || c.ID != 0) throw new Exception("Instance isolation");
        const string json = "{ 'name': 'Hello' }";
        switch (mode)
        {
            case 0: return 1;
            case 1: return JsonConvert.DeserializeObject<Explicit>(json).name == "Hello" ? 1 : 0;
            case 2: return JsonConvert.DeserializeObject<Implicit>(json).name == "Hello" ? 1 : 0;
            case 3: TypeDescriptor.GetConverter(typeof(Implicit)); return 1;
            case 4:
                int result = Run(2);
                TypeDescriptor.Refresh(typeof(Implicit));
                TypeDescriptor.Refresh(typeof(Implicit).Assembly);
                return result;
            default: throw new ArgumentOutOfRangeException();
        }
    }
}

public static class Lifetime
{
    public static void Handler(object sender, EventArgs args) { }

    public static void Wait(System.Threading.ManualResetEventSlim entered,
                            System.Threading.ManualResetEventSlim release)
    {
        entered.Set();
        release.Wait();
        GC.KeepAlive(typeof(Lifetime));
    }
}

// The optional production-host regression calls these through ScriptCore.
public sealed class DependencyProbe : Hazel.Entity
{
    public static int ExplicitContract() => new Probe().Run(1);
    public static int ImplicitContract() => new Probe().Run(2);
    public static int ManagedBytes() => checked((int)GC.GetTotalMemory(false));
}
