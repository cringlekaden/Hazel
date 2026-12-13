using System.Runtime.CompilerServices;
using System.Runtime.Loader;

[MethodImpl(MethodImplOptions.NoInlining)]
static WeakReference Run(string path, int mode)
{
    var context = new AssemblyLoadContext("control", isCollectible: true);
    var resolver = new AssemblyDependencyResolver(path);
    context.Resolving += (alc, name) => resolver.ResolveAssemblyToPath(name) is string file
        ? alc.LoadFromAssemblyPath(file) : null;
    var type = context.LoadFromAssemblyPath(path).GetType("Probe", true);
    var method = type.GetMethod("Run");
    if ((int)method.Invoke(Activator.CreateInstance(type), [mode]) != 1)
        throw new Exception("Probe failed");
    var weak = new WeakReference(context, trackResurrection: true);
    context.Unload();
    return weak;
}

for (int mode = 0; mode <= 4; mode++)
{
    var weak = Run(Path.GetFullPath(args[0]), mode);
    for (int i = 0; i < 2 && weak.IsAlive; i++)
    {
        GC.Collect();
        GC.WaitForPendingFinalizers();
        GC.Collect();
    }
    Console.WriteLine($"mode={mode} retained={weak.IsAlive}");
    if (weak.IsAlive != (mode >= 2)) Environment.ExitCode = 1;
}

// Hold exactly one external root past Unload, then remove it. Keep plugin
// frames and reflection locals out of the observing thread's GC stack.
foreach (string kind in new[] { "handle", "event", "thread" })
{
    var weak = ExerciseRoot(Path.GetFullPath(args[0]), kind);
    GC.Collect();
    GC.WaitForPendingFinalizers();
    GC.Collect();
    Console.WriteLine($"{kind} retained after release={weak.IsAlive}");
    if (weak.IsAlive) Environment.ExitCode = 1;
}

[MethodImpl(MethodImplOptions.NoInlining)]
static WeakReference ExerciseRoot(string path, string kind)
{
    var root = new Root();
    var weak = Attach(path, kind, root);
    GC.Collect();
    GC.WaitForPendingFinalizers();
    GC.Collect();
    if (!weak.IsAlive) throw new Exception($"Missing {kind} root");
    root.Dispose();
    return weak;
}

[MethodImpl(MethodImplOptions.NoInlining)]
static WeakReference Attach(string path, string kind, Root root)
{
    var context = new AssemblyLoadContext(kind, isCollectible: true);
    var type = context.LoadFromAssemblyPath(path).GetType("Lifetime", true);
    if (kind == "handle")
        root.Handle = System.Runtime.InteropServices.GCHandle.Alloc(type);
    else if (kind == "event")
    {
        var handler = type.GetMethod("Handler").CreateDelegate<EventHandler>();
        root.Subscription = new WeakReference<EventHandler>(handler);
        AppDomain.CurrentDomain.ProcessExit += handler;
    }
    else
    {
        var wait = type.GetMethod("Wait").CreateDelegate<Action<ManualResetEventSlim, ManualResetEventSlim>>();
        using var entered = new ManualResetEventSlim();
        var release = root.Release;
        var worker = new Thread(() => wait(entered, release)) { IsBackground = true };
        root.Worker = new WeakReference<Thread>(worker);
        worker.Start();
        entered.Wait();
    }
    var weak = new WeakReference(context, trackResurrection: true);
    context.Unload();
    return weak;
}

sealed class Root : IDisposable
{
    public System.Runtime.InteropServices.GCHandle Handle;
    public WeakReference<EventHandler> Subscription;
    public WeakReference<Thread> Worker;
    public readonly ManualResetEventSlim Release = new();

    public void Dispose()
    {
        if (Handle.IsAllocated) Handle.Free();
        if (Subscription != null && Subscription.TryGetTarget(out var handler))
            AppDomain.CurrentDomain.ProcessExit -= handler;
        Release.Set();
        if (Worker != null && Worker.TryGetTarget(out var worker)) worker.Join();
        Release.Dispose();
    }
}
