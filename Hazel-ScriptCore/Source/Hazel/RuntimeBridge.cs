using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using System.Text;

namespace Hazel;

// Owned by the collectible ScriptCore. No game Type, delegate or instance
// crosses into the process context. Native callers borrow pointers for one call.
internal static unsafe class RuntimeBridge
{
    [StructLayout(LayoutKind.Sequential)]
    private struct Call
    {
        public ulong Id, Other, Tick;
        public byte* Name;
        public byte* Text;
        public void* Value;
        public delegate* unmanaged[Cdecl]<void*, byte*, byte*, byte*, int> Emit;
        public void* Owner;
        public float Delta;
        public int Flag;
    }

    private enum Operation { Discover, Construct, Create, Update, Destroy, Contact, Sensor, Marker,
                             Read, Write, Invoke, Retire }

    private sealed class Script
    {
        public Type Type;
        public MethodInfo Create, Update, Destroy;
        public readonly Dictionary<string, FieldInfo> Fields = new();
    }

    private sealed class Instance
    {
        public Entity Entity;
        public Script Script;
        public Action Create, Destroy;
        public Action<float> Update;
    }

    private static readonly Dictionary<string, Script> Classes = new();
    private static readonly Dictionary<ulong, Instance> Live = new();
    private static readonly UTF8Encoding Utf8 = new(false, true);

    internal static Entity GetInstance(ulong id) => Live.TryGetValue(id, out var entry) ? entry.Entity : null;

    // Coral resolves this once per generation. Dispatch itself never uses
    // process-global reflection or boxes hot callback arguments.
    public static long EntryPoint() => (long)(delegate* unmanaged[Cdecl]<Operation, Call*, int>)&Dispatch;

    private static string Text(byte* value) => Marshal.PtrToStringUTF8((nint)value) ?? "";

    private static void Emit(Call* call, string name, string field = "", string type = "")
    {
        fixed (byte* n = Utf8.GetBytes(name + "\0"))
        fixed (byte* f = Utf8.GetBytes(field + "\0"))
        fixed (byte* t = Utf8.GetBytes(type + "\0"))
            if (call->Emit(call->Owner, n, f, t) == 0) throw new InvalidOperationException("Native metadata rejected");
    }

    private static MethodInfo Callback(Type type, string name, params Type[] signature)
    {
        const BindingFlags flags = BindingFlags.NonPublic | BindingFlags.Public | BindingFlags.Static |
                                   BindingFlags.Instance | BindingFlags.DeclaredOnly;
        for (var current = type; current != typeof(Entity); current = current.BaseType)
        {
            var methods = current.GetMethods(flags).Where(m => m.Name == name).ToArray();
            if (methods.Length == 0) continue;
            if (methods.Length != 1 || methods[0].IsStatic || methods[0].ContainsGenericParameters ||
                methods[0].ReturnType != typeof(void) ||
                !methods[0].GetParameters().Select(p => p.ParameterType).SequenceEqual(signature))
                throw new InvalidOperationException($"Invalid managed callback {type.FullName}.{name}. " +
                    $"Expected an instance method void {name}({(signature.Length == 1 ? "float" : "")}).");
            return methods[0];
        }
        return null;
    }

    private static void Discover(Call* call)
    {
        InternalCalls.ValidateBindings();
        var context = AssemblyLoadContext.GetLoadContext(typeof(Entity).Assembly);
        string name = Text(call->Name);
        var game = context.Assemblies.Single(a => a.GetName().Name == name);
        if (game == typeof(Entity).Assembly)
            throw new InvalidOperationException("The game module points to ScriptCore. Select the game DLL.");
        if (game.GetReferencedAssemblies().Any(a => a.Name == "mscorlib"))
            throw new InvalidOperationException($"{name} references legacy mscorlib. Rebuild for .NET 10 with matching ScriptCore.");
        // Bind the complete project closure while its candidate still owns the
        // search directory. Lazy JIT resolution must not mix two builds on disk.
        var pending = new Queue<Assembly>();
        var visited = new HashSet<Assembly> { game };
        pending.Enqueue(game);
        while (pending.TryDequeue(out var assembly))
        {
            foreach (var reference in assembly.GetReferencedAssemblies())
            {
                var dependency = context.LoadFromAssemblyName(reference);
                if (AssemblyLoadContext.GetLoadContext(dependency) != context) continue;
                if (!string.Equals(reference.FullName, dependency.FullName, StringComparison.OrdinalIgnoreCase))
                    throw new InvalidOperationException($"Expected {reference.FullName}, found {dependency.FullName}");
                if (visited.Add(dependency)) pending.Enqueue(dependency);
            }
        }
        foreach (var type in game.GetTypes())
        {
            if (!type.IsSubclassOf(typeof(Entity)) || type.IsAbstract) continue;
            if (type.ContainsGenericParameters || type.GetConstructor(Type.EmptyTypes) == null)
                throw new InvalidOperationException($"Script {type.FullName} needs a parameterless constructor");
            var script = new Script {
                Type = type, Create = Callback(type, "OnCreate"), Update = Callback(type, "OnUpdate", typeof(float)),
                Destroy = Callback(type, "OnDestroy")
            };
            Classes.Add(type.FullName, script);
            Emit(call, type.FullName);
            foreach (var field in type.GetFields(BindingFlags.Public | BindingFlags.Instance | BindingFlags.DeclaredOnly))
            {
                var ft = field.FieldType;
                if (ft.Assembly != typeof(Entity).Assembly && ft.Assembly != typeof(int).Assembly) continue;
                script.Fields.Add(field.Name, field);
                Emit(call, type.FullName, field.Name, ft.FullName ?? "");
            }
        }
    }

    private static void Transfer<T>(FieldInfo field, Entity target, void* value, bool read) where T : unmanaged
    {
        if (read) Unsafe.WriteUnaligned(value, (T)field.GetValue(target));
        else field.SetValue(target, Unsafe.ReadUnaligned<T>(value));
    }

    private static void Field(Call* call, Instance instance, bool read)
    {
        var field = instance.Script.Fields[Text(call->Name)];
        var entity = instance.Entity;
        var type = field.FieldType;
        void* data = call->Value;
        if (type == typeof(Entity))
        {
            if (read) Unsafe.WriteUnaligned(data, ((Entity)field.GetValue(entity))?.ID ?? 0);
            else
            {
                ulong id = Unsafe.ReadUnaligned<ulong>(data);
                field.SetValue(entity, id == 0 ? null : GetInstance(id) ?? new Entity(id));
            }
        }
        else if (type == typeof(Prefab) || type == typeof(Sprite) || type == typeof(SpriteAnimation))
        {
            if (!read)
            {
                string path = Text(call->Text);
                field.SetValue(entity, type == typeof(Prefab) ? new Prefab(path) :
                    type == typeof(Sprite) ? new Sprite(path, call->Other) : new SpriteAnimation(path, call->Other));
                return;
            }
            string asset = "";
            switch (field.GetValue(entity))
            {
                case Prefab p: asset = p.Path; break;
                case Sprite s: asset = s.Sheet; call->Other = s.ID; break;
                case SpriteAnimation a: asset = a.Sheet; call->Other = a.ID; break;
            }
            if (asset.Length > 32768 || asset.Contains('\0')) throw new ArgumentException("Invalid asset path");
            Emit(call, asset);
        }
        else if (type == typeof(float)) Transfer<float>(field, entity, data, read);
        else if (type == typeof(double)) Transfer<double>(field, entity, data, read);
        else if (type == typeof(bool)) Transfer<bool>(field, entity, data, read);
        else if (type == typeof(char)) Transfer<char>(field, entity, data, read);
        else if (type == typeof(sbyte)) Transfer<sbyte>(field, entity, data, read);
        else if (type == typeof(byte)) Transfer<byte>(field, entity, data, read);
        else if (type == typeof(short)) Transfer<short>(field, entity, data, read);
        else if (type == typeof(ushort)) Transfer<ushort>(field, entity, data, read);
        else if (type == typeof(int)) Transfer<int>(field, entity, data, read);
        else if (type == typeof(uint)) Transfer<uint>(field, entity, data, read);
        else if (type == typeof(long)) Transfer<long>(field, entity, data, read);
        else if (type == typeof(ulong)) Transfer<ulong>(field, entity, data, read);
        else if (type == typeof(Vector2)) Transfer<Vector2>(field, entity, data, read);
        else if (type == typeof(Vector3)) Transfer<Vector3>(field, entity, data, read);
        else if (type == typeof(Vector4)) Transfer<Vector4>(field, entity, data, read);
        else throw new NotSupportedException(type.FullName);
    }

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    private static int Dispatch(Operation op, Call* call)
    {
        try
        {
            ulong id = call->Id;
            switch (op)
            {
                case Operation.Discover: Discover(call); break;
                case Operation.Construct:
                    var script = Classes[Text(call->Name)];
                    var obj = (Entity)Activator.CreateInstance(script.Type);
                    obj.Initialize(id);
                    Live.Add(id, new Instance {
                        Entity = obj, Script = script,
                        Create = script.Create?.CreateDelegate<Action>(obj),
                        Update = script.Update?.CreateDelegate<Action<float>>(obj),
                        Destroy = script.Destroy?.CreateDelegate<Action>(obj)
                    });
                    break;
                case Operation.Create: Live[id].Create?.Invoke(); break;
                case Operation.Update: Live[id].Update?.Invoke(call->Delta); break;
                case Operation.Destroy:
                    if (Live.Remove(id, out var retired)) retired.Destroy?.Invoke();
                    break;
                case Operation.Contact: Live[id].Entity.DispatchBodyContact(call->Other, call->Tick, call->Flag != 0); break;
                case Operation.Sensor: Live[id].Entity.DispatchSensor(call->Other, call->Tick, call->Flag != 0); break;
                case Operation.Marker: Live[id].Entity.DispatchAnimationMarker(Text(call->Name), Text(call->Text), call->Other, call->Tick); break;
                case Operation.Read:
                case Operation.Write: Field(call, Live[id], op == Operation.Read); break;
                case Operation.Invoke:
                    var target = id == 0 ? null : Live[id].Entity;
                    var type = target?.GetType() ?? Classes[Text(call->Text)].Type;
                    var method = type.GetMethod(Text(call->Name), BindingFlags.Public | BindingFlags.NonPublic |
                        (target == null ? BindingFlags.Static : BindingFlags.Instance));
                    var result = method.Invoke(target, call->Value == null ? null : new object[] { Text((byte*)call->Value) });
                    if (result is int number) call->Flag = number;
                    break;
                case Operation.Retire:
                    InternalCalls.Retired = true;
                    Live.Clear();
                    Classes.Clear();
                    break;
                default: throw new ArgumentOutOfRangeException();
            }
            return 1;
        }
        catch (Exception error)
        {
            // Construct registered the object so OnCreate could resolve itself.
            // Failed initialization owes no user OnDestroy, but must release Live.
            if (op == Operation.Create) Live.Remove(call->Id);
            try
            {
                var cause = error is TargetInvocationException { InnerException: {} inner } ? inner : error;
                var message = cause.Message;
                if (op is Operation.Construct or Operation.Create)
                {
                    if (message.Length > 1024) message = message[..1024];
                    if (cause.StackTrace is string stack)
                        message += "\n" + stack[..Math.Min(stack.Length, 2048)];
                }
                if (call->Emit != null) Emit(call, cause.GetType().FullName, message.Replace("\0", "\\0"), "error");
            }
            catch { /* A hostile Message getter cannot cross an unmanaged boundary. */ }
            return 0;
        }
    }
}
