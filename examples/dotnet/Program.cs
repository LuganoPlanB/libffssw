using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

internal sealed class IndexHandle : SafeHandleZeroOrMinusOneIsInvalid
{
    public IndexHandle() : base(ownsHandle: true) { }

    protected override bool ReleaseHandle()
    {
        Native.IndexRelease(handle);
        return true;
    }
}

internal sealed class QueryHandle : SafeHandleZeroOrMinusOneIsInvalid
{
    public QueryHandle() : base(ownsHandle: true) { }

    protected override bool ReleaseHandle()
    {
        Native.QueryRelease(handle);
        return true;
    }
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct Term
{
    internal char* Text;
    internal nuint Units;
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct Options
{
    internal uint Size;
    internal uint Flags;
    internal uint Mode;
    internal uint Reserved;
    internal Term* Terms;
    internal uint TermCount;
    internal uint Combination;
    internal char* Extension;
    internal nuint ExtensionUnits;
}

internal static unsafe class Native
{
    internal const string Library = "ffssw";

    [DllImport(Library, EntryPoint = "ffssw_status_string", CallingConvention = CallingConvention.Cdecl)]
    internal static extern nint StatusString(int status);

    [DllImport(Library, EntryPoint = "ffssw_open_folder", CallingConvention = CallingConvention.Cdecl)]
    internal static extern int OpenFolder(char* root, nuint units, nint cancel, nint context,
        out IndexHandle index, out ulong skipped);

    [DllImport(Library, EntryPoint = "ffssw_query_create_ex", CallingConvention = CallingConvention.Cdecl)]
    internal static extern int CreateQuery(IndexHandle index, Options* options, out QueryHandle query);

    [DllImport(Library, EntryPoint = "ffssw_query_next", CallingConvention = CallingConvention.Cdecl)]
    internal static extern int QueryNext(QueryHandle query, uint* ids, nuint capacity, out nuint written);

    [DllImport(Library, EntryPoint = "ffssw_name_copy", CallingConvention = CallingConvention.Cdecl)]
    internal static extern int NameCopy(QueryHandle query, uint id, char* name, nuint capacity, out nuint needed);

    [DllImport(Library, EntryPoint = "ffssw_query_release", CallingConvention = CallingConvention.Cdecl)]
    internal static extern void QueryRelease(nint query);

    [DllImport(Library, EntryPoint = "ffssw_index_release", CallingConvention = CallingConvention.Cdecl)]
    internal static extern void IndexRelease(nint index);
}

internal static unsafe class Program
{
    private const int Ok = 0;
    private const int BufferTooSmall = 4;
    private const uint FilesOnly = 1;
    private const uint DirectoriesOnly = 2;

    private static void Require(string operation, int status, int expected = Ok)
    {
        if (status != expected)
        {
            string? name = Marshal.PtrToStringAnsi(Native.StatusString(status));
            throw new InvalidOperationException($"{operation}: {name} ({status})");
        }
    }

    private static void PrintNames(QueryHandle query)
    {
        const int Capacity = 64;
        uint* ids = stackalloc uint[Capacity];
        while (true)
        {
            Require("read query", Native.QueryNext(query, ids, Capacity, out nuint written));
            if (written == 0)
                return;

            for (nuint i = 0; i < written; ++i)
            {
                uint id = ids[i];
                Require("measure basename", Native.NameCopy(query, id, null, 0, out nuint needed),
                    BufferTooSmall);
                var name = new char[checked((int)needed)];
                fixed (char* buffer = name)
                    Require("copy basename", Native.NameCopy(query, id, buffer, needed, out needed));
                Console.Write(new string(name, 0, checked((int)needed - 1)));
                Console.Write('\n');
            }
        }
    }

    private static void Search(string folder, string needle, uint flags)
    {
        IndexHandle index;
        int status;
        fixed (char* root = folder)
            status = Native.OpenFolder(root, (nuint)folder.Length, 0, 0, out index, out _);

        using (index)
        {
            Require("open folder", status);
            QueryHandle query;
            fixed (char* text = needle)
            {
                var term = new Term { Text = text, Units = (nuint)needle.Length };
                var options = new Options
                {
                    Size = (uint)sizeof(Options),
                    Flags = flags,
                    Terms = &term,
                    TermCount = 1,
                };
                status = Native.CreateQuery(index, &options, out query);
            }
            using (query)
            {
                Require("create query", status);
                PrintNames(query);
            }
        }
    }

    private static int Main(string[] args)
    {
        const string Usage = "Usage: Search <sdk> <folder> <term> [--repeat N | --invalid-options]";
        int repeat = 1;
        uint flags = FilesOnly;
        if (args.Length != 3)
        {
            if (args.Length == 4 && args[3] == "--invalid-options")
                flags |= DirectoriesOnly;
            else if (args.Length != 5 || args[3] != "--repeat" ||
                     !int.TryParse(args[4], out repeat) || repeat < 1)
            {
                Console.Error.WriteLine(Usage);
                return 2;
            }
        }

        try
        {
            if (!OperatingSystem.IsWindows() || RuntimeInformation.ProcessArchitecture != Architecture.X64 ||
                sizeof(Options) != 48)
                throw new PlatformNotSupportedException("The example requires Windows x64 .NET and SDK.");

            string dll = Path.Combine(Path.GetFullPath(args[0]), "bin", "ffssw.dll");
            var assembly = typeof(Native).Assembly;
            // Keep the module loaded for the lifetime of the P/Invoke stubs.
            nint library = NativeLibrary.Load(dll, assembly,
                DllImportSearchPath.UseDllDirectoryForDependencies | DllImportSearchPath.System32);
            NativeLibrary.SetDllImportResolver(assembly, (name, _, _) => name == Native.Library ? library : 0);

            Console.OutputEncoding = new UTF8Encoding(encoderShouldEmitUTF8Identifier: false);
            string folder = Path.GetFullPath(args[1]);
            for (int i = 0; i < repeat; ++i)
                Search(folder, args[2], flags);
            return 0;
        }
        catch (Exception error) when (error is ArgumentException or IOException or InvalidOperationException or
                                      NotSupportedException or DllNotFoundException or BadImageFormatException or
                                      EntryPointNotFoundException)
        {
            Console.Error.WriteLine(error.Message);
            return 1;
        }
    }
}
