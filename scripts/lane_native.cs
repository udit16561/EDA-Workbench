// Native helpers for pinned "lanes" (loaded by scripts/host_profile.ps1 with Add-Type).
// C# 5 only: Windows PowerShell 5.1 compiles this with the .NET Framework compiler.
//
// * Topology.Query(): every logical processor with its processor group, index in the group,
//   physical core, NUMA node and L3 cache domain (GetLogicalProcessorInformationEx, all groups).
// * Launcher.Start(): CreateProcessW SUSPENDED with BELOW_NORMAL_PRIORITY_CLASS, assign it to a new
//   Job Object whose group affinity (JobObjectGroupInformationEx) is the lane and whose priority
//   class limit is BelowNormal, then ResumeThread. No instruction runs unpinned, and every
//   descendant joins the job automatically (no breakaway allowed), so the lane and the priority
//   hold for the whole tree and cannot be raised by a child.
//   Why a job: on Windows 11 new processes are multi-group by default (groups 0,1 here), and
//   SetProcessAffinityMask then fails with ERROR_INVALID_PARAMETER unless the primary group happens
//   to match; PROC_THREAD_ATTRIBUTE_GROUP_AFFINITY in CreateProcess was rejected with the same error.
// * Probe.Describe(pid): group, affinity mask and priority class of any process (for tests).
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;

namespace EdaLane {

public class LogicalCpu {
    public int Group;     // processor group
    public int Index;     // bit index inside the group
    public int Global;    // running number over all groups (group 0 first)
    public int Core;      // physical core id (order of enumeration)
    public int Node;      // NUMA node number
    public int L3;        // L3 cache domain id (CCX on AMD Zen)
    public double Load;   // filled by the PowerShell side
}

public static class Topology {
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GetLogicalProcessorInformationEx(int relationship, IntPtr buffer, ref uint length);

    struct GroupMask { public int Group; public ulong Mask; }

    static List<GroupMask> ReadMasks(IntPtr u, int countOffset, int arrayOffset) {
        var list = new List<GroupMask>();
        int count = Marshal.ReadInt16(u, countOffset);
        if (count == 0) count = 1;  // pre-Windows 10 layout: a single GroupMask
        for (int i = 0; i < count; i++) {
            GroupMask g;
            g.Mask = (ulong)Marshal.ReadInt64(u, arrayOffset + 16 * i);
            g.Group = Marshal.ReadInt16(u, arrayOffset + 16 * i + 8);
            list.Add(g);
        }
        return list;
    }

    public static List<LogicalCpu> Query() {
        uint len = 0;
        GetLogicalProcessorInformationEx(0xFFFF, IntPtr.Zero, ref len);
        IntPtr buf = Marshal.AllocHGlobal((int)len);
        var cores = new List<List<GroupMask>>();
        var nodes = new List<KeyValuePair<int, List<GroupMask>>>();
        var l3 = new List<List<GroupMask>>();
        try {
            if (!GetLogicalProcessorInformationEx(0xFFFF, buf, ref len)) throw new Win32Exception();
            long off = 0;
            while (off < len) {
                IntPtr p = new IntPtr(buf.ToInt64() + off);
                int rel = Marshal.ReadInt32(p, 0);
                int size = Marshal.ReadInt32(p, 4);
                IntPtr u = new IntPtr(p.ToInt64() + 8);
                if (rel == 0) cores.Add(ReadMasks(u, 22, 24));                       // RelationProcessorCore
                else if (rel == 1) nodes.Add(new KeyValuePair<int, List<GroupMask>>(  // RelationNumaNode
                         Marshal.ReadInt32(u, 0), ReadMasks(u, 22, 24)));
                else if (rel == 2 && Marshal.ReadByte(u, 0) == 3) l3.Add(ReadMasks(u, 30, 32));  // L3 cache
                off += size;
            }
        } finally {
            Marshal.FreeHGlobal(buf);
        }

        var byKey = new SortedDictionary<long, LogicalCpu>();
        for (int c = 0; c < cores.Count; c++)
            foreach (var gm in cores[c])
                for (int b = 0; b < 64; b++)
                    if ((gm.Mask & (1UL << b)) != 0) {
                        var cpu = new LogicalCpu();
                        cpu.Group = gm.Group; cpu.Index = b; cpu.Core = c; cpu.Node = -1; cpu.L3 = -1;
                        byKey[(long)gm.Group * 64 + b] = cpu;
                    }
        foreach (var n in nodes)
            foreach (var gm in n.Value)
                foreach (var cpu in byKey.Values)
                    if (cpu.Group == gm.Group && (gm.Mask & (1UL << cpu.Index)) != 0) cpu.Node = n.Key;
        for (int i = 0; i < l3.Count; i++)
            foreach (var gm in l3[i])
                foreach (var cpu in byKey.Values)
                    if (cpu.Group == gm.Group && (gm.Mask & (1UL << cpu.Index)) != 0) cpu.L3 = i;
        var result = new List<LogicalCpu>(byKey.Values);
        for (int i = 0; i < result.Count; i++) result[i].Global = i;
        return result;
    }
}

// Per-logical-processor busy time, read per processor group with NtQuerySystemInformationEx
// (SystemProcessorPerformanceInformation). This is the raw data the "\Processor Information(*)\
// % Processor Time" counter is computed from; used when performance counters are unavailable.
public static class CpuTimes {
    [StructLayout(LayoutKind.Sequential)]
    struct SPPI { public long Idle, Kernel, User, Dpc, Interrupt; public int InterruptCount; int pad; }
    [DllImport("ntdll.dll")]
    static extern int NtQuerySystemInformationEx(int cls, ref ushort group, int inLen, IntPtr buf, int len, out int retLen);
    [DllImport("kernel32.dll")] static extern ushort GetActiveProcessorGroupCount();

    // Returns [group][index] -> {idle, total} in 100 ns units.
    public static long[][][] Snapshot() {
        int groups = GetActiveProcessorGroupCount();
        var result = new long[groups][][];
        int sz = Marshal.SizeOf(typeof(SPPI));
        for (ushort g = 0; g < groups; g++) {
            IntPtr buf = Marshal.AllocHGlobal(sz * 64);
            try {
                int ret; ushort grp = g;
                int st = NtQuerySystemInformationEx(8, ref grp, 2, buf, sz * 64, out ret);
                if (st != 0) throw new Win32Exception("NtQuerySystemInformationEx status 0x" + st.ToString("X"));
                int n = ret / sz;
                result[g] = new long[n][];
                for (int i = 0; i < n; i++) {
                    var s = (SPPI)Marshal.PtrToStructure(new IntPtr(buf.ToInt64() + i * sz), typeof(SPPI));
                    result[g][i] = new long[] { s.Idle, s.Kernel + s.User };  // KernelTime includes idle
                }
            } finally {
                Marshal.FreeHGlobal(buf);
            }
        }
        return result;
    }
}

public class Started {
    public IntPtr Process;
    public IntPtr Job;   // keeps the lane limits alive; closed by Launcher.Close
    public int Pid;
}

public static class Launcher {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct STARTUPINFO {
        public int cb; public string lpReserved; public string lpDesktop; public string lpTitle;
        public int dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
        public short wShowWindow, cbReserved2; public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct PROCESS_INFORMATION { public IntPtr hProcess, hThread; public int dwProcessId, dwThreadId; }
    [StructLayout(LayoutKind.Sequential)]
    struct GROUP_AFFINITY { public UIntPtr Mask; public ushort Group, R0, R1, R2; }
    [StructLayout(LayoutKind.Sequential)]
    struct SECURITY_ATTRIBUTES { public int nLength; public IntPtr lpSecurityDescriptor; public bool bInheritHandle; }

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool CreateProcessW(string app, StringBuilder cmd, IntPtr pa, IntPtr ta, bool inherit, uint flags,
                                      IntPtr env, string cwd, ref STARTUPINFO si, out PROCESS_INFORMATION pi);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern IntPtr CreateJobObjectW(IntPtr sa, string name);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool SetInformationJobObject(IntPtr job, int cls, IntPtr info, int len);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool SetThreadGroupAffinity(IntPtr h, ref GROUP_AFFINITY a, IntPtr previous);
    [DllImport("kernel32.dll", SetLastError = true)] static extern uint ResumeThread(IntPtr h);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool TerminateProcess(IntPtr h, uint code);
    [DllImport("kernel32.dll", SetLastError = true)] static extern uint WaitForSingleObject(IntPtr h, uint ms);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool GetExitCodeProcess(IntPtr h, out uint code);
    [DllImport("kernel32.dll", SetLastError = true)] public static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern IntPtr CreateFileW(string name, uint access, uint share, ref SECURITY_ATTRIBUTES sa, uint disposition,
                                     uint flags, IntPtr template);

    const uint CREATE_SUSPENDED = 0x4, BELOW_NORMAL_PRIORITY_CLASS = 0x4000;
    const int JobObjectBasicLimitInformation = 2, JobObjectGroupInformationEx = 14;
    const int JOB_OBJECT_LIMIT_PRIORITY_CLASS = 0x20;

    // The lane's job: group affinity + BelowNormal priority class for every process in it.
    static IntPtr CreateLaneJob(int group, ulong mask) {
        IntPtr job = CreateJobObjectW(IntPtr.Zero, null);
        if (job == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error(), "CreateJobObject");
        IntPtr buf = Marshal.AllocHGlobal(64);
        try {
            // JOBOBJECT_BASIC_LIMIT_INFORMATION (x64, 64 bytes): LimitFlags @16, PriorityClass @56.
            for (int i = 0; i < 64; i += 4) Marshal.WriteInt32(buf, i, 0);
            Marshal.WriteInt32(buf, 16, JOB_OBJECT_LIMIT_PRIORITY_CLASS);
            Marshal.WriteInt32(buf, 56, (int)BELOW_NORMAL_PRIORITY_CLASS);
            if (!SetInformationJobObject(job, JobObjectBasicLimitInformation, buf, 64))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "job priority limit");
            var aff = new GROUP_AFFINITY();
            aff.Mask = new UIntPtr(mask); aff.Group = (ushort)group;
            Marshal.StructureToPtr(aff, buf, false);
            if (!SetInformationJobObject(job, JobObjectGroupInformationEx, buf, Marshal.SizeOf(typeof(GROUP_AFFINITY))))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "job group affinity (group " + group + ", mask 0x" + mask.ToString("X") + ")");
        } catch {
            CloseHandle(job);
            throw;
        } finally {
            Marshal.FreeHGlobal(buf);
        }
        return job;
    }
    const int STARTF_USESTDHANDLES = 0x100;

    static IntPtr OpenInheritable(string path, bool write) {
        var sa = new SECURITY_ATTRIBUTES();
        sa.nLength = Marshal.SizeOf(sa); sa.bInheritHandle = true;
        // write: GENERIC_WRITE, share read|write, CREATE_ALWAYS; read: GENERIC_READ, OPEN_EXISTING
        IntPtr h = write ? CreateFileW(path, 0x40000000, 3, ref sa, 2, 0x80, IntPtr.Zero)
                         : CreateFileW(path, 0x80000000, 3, ref sa, 3, 0x80, IntPtr.Zero);
        if (h == new IntPtr(-1)) throw new Win32Exception(Marshal.GetLastWin32Error(), "CreateFile " + path);
        return h;
    }

    // Starts `commandLine` (exe resolved via PATH) suspended, pins it to `mask` in processor `group`
    // at BelowNormal, then resumes it. stdout/stderr go to the given files, stdin is NUL.
    public static Started Start(string commandLine, string cwd, int group, ulong mask, string stdoutPath, string stderrPath) {
        IntPtr hIn = OpenInheritable("NUL", false), hOut = OpenInheritable(stdoutPath, true), hErr = OpenInheritable(stderrPath, true);
        try {
            var si = new STARTUPINFO();
            si.cb = Marshal.SizeOf(typeof(STARTUPINFO));
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdInput = hIn; si.hStdOutput = hOut; si.hStdError = hErr;
            PROCESS_INFORMATION pi;
            if (!CreateProcessW(null, new StringBuilder(commandLine), IntPtr.Zero, IntPtr.Zero, true,
                                CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS,
                                IntPtr.Zero, string.IsNullOrEmpty(cwd) ? null : cwd, ref si, out pi))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "CreateProcess failed (" + Marshal.GetLastWin32Error() + "): " + commandLine);
            IntPtr job = IntPtr.Zero;
            try {
                job = CreateLaneJob(group, mask);
                if (!AssignProcessToJobObject(job, pi.hProcess))
                    throw new Win32Exception(Marshal.GetLastWin32Error(), "AssignProcessToJobObject");
                // The job affinity applies to all threads; also pin the suspended primary thread explicitly.
                var aff = new GROUP_AFFINITY();
                aff.Mask = new UIntPtr(mask); aff.Group = (ushort)group;
                SetThreadGroupAffinity(pi.hThread, ref aff, IntPtr.Zero);
            } catch {
                TerminateProcess(pi.hProcess, 1);
                CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
                if (job != IntPtr.Zero) CloseHandle(job);
                throw;
            }
            ResumeThread(pi.hThread);
            CloseHandle(pi.hThread);
            var s = new Started();
            s.Process = pi.hProcess; s.Pid = pi.dwProcessId; s.Job = job;
            return s;
        } finally {
            CloseHandle(hIn); CloseHandle(hOut); CloseHandle(hErr);
        }
    }

    public static bool WaitExit(Started s, int ms) { return WaitForSingleObject(s.Process, (uint)ms) == 0; }
    public static int ExitCode(Started s) { uint c; GetExitCodeProcess(s.Process, out c); return unchecked((int)c); }
    public static void Close(Started s) {
        if (s.Process != IntPtr.Zero) { CloseHandle(s.Process); s.Process = IntPtr.Zero; }
        if (s.Job != IntPtr.Zero) { CloseHandle(s.Job); s.Job = IntPtr.Zero; }
    }
}

public static class Probe {
    [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GetProcessGroupAffinity(IntPtr h, ref ushort count, [Out] ushort[] groups);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GetProcessAffinityMask(IntPtr h, out UIntPtr processMask, out UIntPtr systemMask);
    [DllImport("kernel32.dll", SetLastError = true)] static extern uint GetPriorityClass(IntPtr h);

    // "groups=<g,...> mask=0x<hex> priority=<class>" or null if the process cannot be opened.
    public static string Describe(int pid) {
        IntPtr h = OpenProcess(0x1000, false, pid);  // PROCESS_QUERY_LIMITED_INFORMATION
        if (h == IntPtr.Zero) return null;
        try {
            ushort n = 8; var groups = new ushort[8];
            string g = GetProcessGroupAffinity(h, ref n, groups) ? string.Join(",", Array.ConvertAll(groups, x => x.ToString()), 0, n) : "?";
            UIntPtr pm, sm;
            string m = GetProcessAffinityMask(h, out pm, out sm) ? "0x" + pm.ToUInt64().ToString("X") : "?";
            uint pc = GetPriorityClass(h);
            string p = pc == 0x4000 ? "BelowNormal" : pc == 0x40 ? "Idle" : pc == 0x20 ? "Normal" : pc == 0x8000 ? "AboveNormal" : pc == 0x80 ? "High" : "0x" + pc.ToString("X");
            return "groups=" + g + " mask=" + m + " priority=" + p;
        } finally {
            Launcher.CloseHandle(h);
        }
    }
}

}  // namespace EdaLane
