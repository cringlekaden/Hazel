// Read the selected distribution's PE metadata without executing project code.
using System;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Reflection.Metadata;
using System.Reflection.PortableExecutable;
using System.Security.Cryptography;

static class PackageAudit
{
    sealed class ManagedAssembly : IDisposable
    {
        readonly PEReader Pe;
        public readonly MetadataReader Metadata;
        public readonly AssemblyName Identity;
        public readonly string FilePath;
        public readonly Dictionary<string, TypeDefinitionHandle> Types = new(StringComparer.Ordinal);

        public ManagedAssembly(string path)
        {
            FilePath = Path.GetFullPath(path);
            Identity = AssemblyName.GetAssemblyName(FilePath);
            Pe = new PEReader(File.OpenRead(FilePath));
            try
            {
                Metadata = Pe.GetMetadataReader();
                foreach (var handle in Metadata.TypeDefinitions)
                    Types.Add(TypeName(handle), handle);
            }
            catch
            {
                Pe.Dispose();
                throw;
            }
        }

        public void Dispose() => Pe.Dispose();

        public string TypeName(TypeDefinitionHandle handle)
        {
            var definition = Metadata.GetTypeDefinition(handle);
            var declaring = definition.GetDeclaringType();
            var name = Metadata.GetString(definition.Name);
            return declaring.IsNil ? QualifiedName(definition.Namespace, definition.Name) : TypeName(declaring) + "+" + name;
        }

        public string QualifiedName(StringHandle ns, StringHandle name) => ns.IsNil
            ? Metadata.GetString(name) : Metadata.GetString(ns) + "." + Metadata.GetString(name);

        public AssemblyName Reference(AssemblyReferenceHandle handle)
        {
            var reference = Metadata.GetAssemblyReference(handle);
            var identity = new AssemblyName
            {
                Name = Metadata.GetString(reference.Name),
                Version = reference.Version,
                CultureName = Metadata.GetString(reference.Culture),
                Flags = (AssemblyNameFlags)reference.Flags,
            };
            var key = Metadata.GetBlobBytes(reference.PublicKeyOrToken);
            if ((reference.Flags & AssemblyFlags.PublicKey) != 0)
                identity.SetPublicKey(key);
            else
                identity.SetPublicKeyToken(key);
            return identity;
        }

        public string? TargetFramework()
        {
            foreach (var handle in Metadata.GetAssemblyDefinition().GetCustomAttributes())
            {
                var attribute = Metadata.GetCustomAttribute(handle);
                if (attribute.Constructor.Kind != HandleKind.MemberReference)
                    continue;
                var constructor = Metadata.GetMemberReference((MemberReferenceHandle)attribute.Constructor);
                if (constructor.Parent.Kind != HandleKind.TypeReference)
                    continue;
                var reference = Metadata.GetTypeReference((TypeReferenceHandle)constructor.Parent);
                if (QualifiedName(reference.Namespace, reference.Name) != "System.Runtime.Versioning.TargetFrameworkAttribute")
                    continue;
                var blob = Metadata.GetBlobReader(attribute.Value);
                if (blob.ReadUInt16() != 1)
                    throw new BadImageFormatException("Invalid target framework metadata in " + FilePath);
                return blob.ReadSerializedString();
            }
            return null;
        }
    }

    static readonly Dictionary<string, ManagedAssembly> Project = new(StringComparer.OrdinalIgnoreCase);
    static readonly Dictionary<string, AssemblyName> Runtime = new(StringComparer.OrdinalIgnoreCase);

    static void ReadRuntime(string path)
    {
        foreach (var file in Directory.EnumerateFiles(path, "*.dll"))
        {
            using var pe = new PEReader(File.OpenRead(file));
            if (!pe.HasMetadata || !pe.GetMetadataReader().IsAssembly)
                continue;
            var identity = AssemblyName.GetAssemblyName(file);
            Runtime.Add(identity.Name!, identity);
        }
    }

    static void CoreContract(ManagedAssembly core)
    {
        if (core.Identity.Name != "Hazel-ScriptCore" || !core.Types.ContainsKey("Hazel.APIContractV1")
            || core.TargetFramework() != ".NETCoreApp,Version=v10.0")
            throw new InvalidOperationException("Incompatible ScriptCore API contract. Rebuild matching SDK tools.");
    }

    static bool Compatible(AssemblyName requested, AssemblyName candidate, bool framework) =>
        string.Equals(requested.Name, candidate.Name, StringComparison.OrdinalIgnoreCase)
        && string.Equals(requested.CultureName ?? "", candidate.CultureName ?? "", StringComparison.OrdinalIgnoreCase)
        && (requested.GetPublicKeyToken() ?? Array.Empty<byte>()).AsSpan()
            .SequenceEqual(candidate.GetPublicKeyToken() ?? Array.Empty<byte>())
        && (framework ? candidate.Version >= requested.Version : candidate.Version == requested.Version);

    static void Validate(ManagedAssembly owner, ManagedAssembly core, bool exactInventory)
    {
        if (owner.TargetFramework()?.StartsWith(".NETFramework,", StringComparison.Ordinal) == true)
            throw new InvalidOperationException($"Rebuild the .NET Framework assembly {owner.FilePath} for .NET 10 before packaging.");
        foreach (var handle in owner.Metadata.AssemblyReferences)
        {
            var dependency = owner.Reference(handle);
            if (Project.TryGetValue(dependency.Name!, out var target))
            {
                if (!Compatible(dependency, target.Identity, false))
                    throw new InvalidOperationException($"Managed dependency identity mismatch: {dependency.FullName} at {target.FilePath}");
                if (target != core)
                {
                    var sibling = Path.Combine(Path.GetDirectoryName(owner.FilePath)!, dependency.Name + ".dll");
                    if (exactInventory && (target.FilePath != sibling || Path.GetFileName(sibling) != dependency.Name + ".dll"))
                        throw new InvalidOperationException($"Expected the selected dependency beside its assembly at {sibling}, got {target.FilePath}");
                    if (!File.Exists(sibling))
                        throw new InvalidOperationException($"Dependency is absent beside its project assembly: {dependency.FullName} (referenced by {owner.FilePath})");
                    if (!Compatible(dependency, AssemblyName.GetAssemblyName(sibling), false))
                        throw new InvalidOperationException($"Managed dependency identity mismatch: {dependency.FullName} at {sibling}");
                }
            }
            else if (!Runtime.TryGetValue(dependency.Name!, out var framework) || !Compatible(dependency, framework, true))
                throw new InvalidOperationException($"Dependency is absent from project assets and packaged .NET: {dependency.FullName} (referenced by {owner.FilePath})");
        }
        foreach (var handle in owner.Metadata.TypeDefinitions)
        {
            foreach (var member in owner.Metadata.GetTypeDefinition(handle).GetMethods())
            {
                var method = owner.Metadata.GetMethodDefinition(member);
                if ((method.Attributes & MethodAttributes.PinvokeImpl) != 0)
                    throw new InvalidOperationException("Project P/Invoke needs explicit native redistribution support before packaging: "
                        + owner.TypeName(handle) + "." + owner.Metadata.GetString(method.Name));
            }
        }
        Console.WriteLine("Validated managed assembly: " + owner.Identity.Name);
    }

    // The legacy audit validates every supplied assembly independently. A
    // reviewed game may carry only the module and its actual PE references.
    static void RequireReachable(ManagedAssembly? module, ManagedAssembly core)
    {
        var reached = new HashSet<ManagedAssembly> { core };
        var pending = new Stack<ManagedAssembly>();
        if (module != null)
            pending.Push(module);
        while (pending.TryPop(out var current))
        {
            if (!reached.Add(current))
                continue;
            foreach (var handle in current.Metadata.AssemblyReferences)
            {
                var reference = current.Metadata.GetAssemblyReference(handle);
                if (Project.TryGetValue(current.Metadata.GetString(reference.Name), out var target))
                    pending.Push(target);
            }
        }
        foreach (var assembly in Project.Values)
            if (!reached.Contains(assembly))
                throw new InvalidOperationException("Remove the unreferenced project assembly from the export: " + assembly.FilePath);
    }

    static (ManagedAssembly Owner, string Name)? ResolveName(ManagedAssembly owner, TypeReferenceHandle handle)
    {
        var reference = owner.Metadata.GetTypeReference(handle);
        switch (reference.ResolutionScope.Kind)
        {
            case HandleKind.AssemblyReference:
                var identity = owner.Reference((AssemblyReferenceHandle)reference.ResolutionScope);
                return Project.TryGetValue(identity.Name!, out var target)
                    ? (target, owner.QualifiedName(reference.Namespace, reference.Name)) : null;
            case HandleKind.ModuleDefinition:
                return (owner, owner.QualifiedName(reference.Namespace, reference.Name));
            case HandleKind.TypeReference:
                var outer = ResolveName(owner, (TypeReferenceHandle)reference.ResolutionScope);
                return outer is { } parent ? (parent.Owner, parent.Name + "+" + owner.Metadata.GetString(reference.Name)) : null;
            default:
                throw new InvalidOperationException("Project scripts must use single-module assemblies: " + owner.FilePath);
        }
    }

    static (ManagedAssembly Owner, TypeDefinitionHandle Type)? ResolveType(ManagedAssembly owner, EntityHandle handle)
    {
        if (handle.IsNil)
            return null;
        if (handle.Kind == HandleKind.TypeSpecification)
        {
            var signature = owner.Metadata.GetBlobReader(owner.Metadata.GetTypeSpecification((TypeSpecificationHandle)handle).Signature);
            if (signature.ReadSignatureTypeCode() != SignatureTypeCode.GenericTypeInstance
                || signature.ReadSignatureTypeCode() != SignatureTypeCode.TypeHandle)
                throw new BadImageFormatException("Invalid base type signature in " + owner.FilePath);
            handle = signature.ReadTypeHandle();
        }
        if (handle.Kind == HandleKind.TypeDefinition)
            return (owner, (TypeDefinitionHandle)handle);
        if (handle.Kind == HandleKind.TypeReference && ResolveName(owner, (TypeReferenceHandle)handle) is { } resolved)
        {
            if (!resolved.Owner.Types.TryGetValue(resolved.Name, out var target))
                throw new TypeLoadException("Missing managed type " + resolved.Name + " in " + resolved.Owner.FilePath);
            return (resolved.Owner, target);
        }
        return null;
    }

    static bool DerivesFromEntity(ManagedAssembly module, TypeDefinitionHandle type, ManagedAssembly core)
    {
        var ancestry = new HashSet<(ManagedAssembly, TypeDefinitionHandle)> { (module, type) };
        for (var current = ResolveType(module, module.Metadata.GetTypeDefinition(type).BaseType);
            current is { } parent; current = ResolveType(parent.Owner, parent.Owner.Metadata.GetTypeDefinition(parent.Type).BaseType))
        {
            if (!ancestry.Add(parent))
                throw new TypeLoadException("Cyclic type hierarchy in " + module.FilePath);
            if (parent.Owner == core && parent.Owner.TypeName(parent.Type) == "Hazel.Entity")
                return true;
        }
        return false;
    }

    static ManagedAssembly Register(string path)
    {
        var assembly = new ManagedAssembly(path);
        var name = assembly.Identity.Name!;
        if (Runtime.ContainsKey(name))
        {
            assembly.Dispose();
            throw new InvalidOperationException("Project assembly conflicts with packaged runtime: " + name);
        }
        if (Project.TryAdd(name, assembly))
            return assembly;
        assembly.Dispose();
        var previous = Project[name];
        using var existingFile = File.OpenRead(previous.FilePath);
        using var newFile = File.OpenRead(path);
        if (!SHA256.HashData(existingFile).AsSpan().SequenceEqual(SHA256.HashData(newFile)))
            throw new InvalidOperationException("Conflicting managed assemblies: " + name);
        return previous;
    }

    static int Main(string[] args)
    {
        Console.OutputEncoding = new System.Text.UTF8Encoding(false);
        try
        {
            if (args.Length == 2 && args[0] == "--core-contract")
            {
                using var coreAssembly = new ManagedAssembly(args[1]);
                CoreContract(coreAssembly);
                Console.WriteLine("HAZEL_SCRIPTCORE_CONTRACT=1");
                return 0;
            }
            bool exactInventory = args.Length == 6 && args[5] == "--require-reachable";
            if (args.Length != 5 && !exactInventory)
                throw new ArgumentException("PackageAudit Core.dll Project.dll-or-- AssemblyInventory.txt FrameworkRoot Coral.Managed.dll [--require-reachable]");
            ReadRuntime(args[3]);
            var coral = AssemblyName.GetAssemblyName(args[4]);
            Runtime.Add(coral.Name!, coral);
            var core = Register(args[0]);
            CoreContract(core);
            var selected = new HashSet<ManagedAssembly> { core };
            foreach (var path in File.ReadLines(args[2]))
            {
                var assembly = Register(path);
                if (exactInventory && !selected.Add(assembly))
                    throw new InvalidOperationException("Duplicate managed assembly in the export: " + path);
            }
            var module = args[1] == "-" ? null : Register(args[1]);
            if (exactInventory && module != null && (module == core || module.FilePath != Path.GetFullPath(args[1])))
                throw new InvalidOperationException("Conflicting project module in the export: " + args[1]);
            foreach (var assembly in Project.Values)
                Validate(assembly, core, exactInventory);
            if (exactInventory)
                RequireReachable(module, core);
            if (module != null)
            {
                foreach (var handle in module.Metadata.TypeDefinitions)
                {
                    var type = module.Metadata.GetTypeDefinition(handle);
                    if ((type.Attributes & (TypeAttributes.Abstract | TypeAttributes.Interface)) == 0
                        && type.GetGenericParameters().Count == 0 && DerivesFromEntity(module, handle, core))
                        Console.WriteLine("SCRIPT " + module.TypeName(handle));
                }
            }
            return 0;
        }
        catch (Exception error)
        {
            Console.Error.WriteLine("Package validation failed: " + error.Message);
            return 1;
        }
        finally
        {
            foreach (var assembly in Project.Values)
                assembly.Dispose();
        }
    }
}
