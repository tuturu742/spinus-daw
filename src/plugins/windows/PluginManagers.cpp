#include "PluginManagers.h"
#include "core/ChildProcess.h"

namespace spinus::plugins
{
std::vector<PluginManager> PluginManager::list (const WindowsPlugins& windows)
{
    const auto programs = windows.getPrefix().getChildFile ("drive_c/Program Files");
    const auto native = programs.getChildFile ("Native Instruments/Native Access");
    auto installers = native.getChildFile ("resources/daemon/win")
                          .findChildFiles (juce::File::findFiles, false, "NTKDaemon * Setup PC.exe");
    installers.sort();
    auto spitfire = programs.getChildFile ("Spitfire Audio/Spitfire Audio.exe");
    if (! spitfire.existsAsFile())
    {
        const auto other =
            programs.getSiblingFile ("Program Files (x86)").getChildFile ("Spitfire Audio/Spitfire Audio.exe");
        if (other.existsAsFile())
            spitfire = other;
    }
    return { { "Native Access", native.getChildFile ("Native Access.exe"), installers.getLast(),
               "Use software rendering" },
             { "Spitfire Audio", spitfire, {}, "Use Wine's built-in graphics libraries" },
             { "SINE Player", programs.getChildFile ("SINE Player/SINE Player.exe"), {}, "Use software rendering" } };
}

juce::StringArray PluginManager::actions (const juce::String& manager)
{
    juce::StringArray result { "install", "launch", "rescan" };
    if (manager == "Native Access")
        result.addArray ({ "install-service", "query", "start", "stop" });
    return result;
}

juce::StringArray PluginManager::command (const WindowsPlugins& windows, const WindowsPlugins::Runtime& runtime,
                                          const juce::String& action, const juce::File& installer,
                                          bool compatibility) const
{
    if (! actions (name).contains (action) || action == "rescan")
        return {};
    const bool launch = action == "launch";
    const auto file = launch ? application : action == "install-service" ? serviceInstaller : installer;
    juce::StringArray args;
    if (launch || action == "install" || action == "install-service")
    {
        if (! file.existsAsFile() || ! file.hasFileExtension ("exe"))
            return {};
        args.add (file.getFullPathName());
        if (launch && compatibility && name == "Native Access")
            args.addArray ({ "--disable-gpu", "--in-process-gpu" });
    }
    else
        args = { "sc", action, "NTKDaemonService" };
    auto cmd = windows.wineCommand (runtime, args);
    // Built-in D3D alone can leave SINE with an invisible 113 x 2 window. Ask Wine to fall
    // back to GDI for this child only, without touching Direct3D for the DAW or the prefix.
    if (launch && compatibility && name == "SINE Player")
        cmd.insert (1, "WINE_D3D_CONFIG=renderer=gdi");
    for (auto& arg : cmd)
        if (arg.startsWith ("WINEDLLOVERRIDES="))
        {
            if (action == "install" && name == "Native Access")
                arg << ";powershell.exe=d";
            if (launch && compatibility && name != "Native Access")
                arg << ";d3d11,dxgi,d2d1=b";
        }
    return cmd;
}

juce::String PluginManager::startupProblem (const juce::File& log, juce::int64 offset)
{
    const auto size = log.getSize();
    if (size <= offset)
        return {};
    juce::FileInputStream input (log);
    if (! input.openedOk() || ! input.setPosition (juce::jmax (offset, size - 16384)))
        return {};
    juce::MemoryBlock bytes;
    input.readIntoMemoryBlock (bytes, 16384);
    const auto recent = bytes.toString();
    if (recent.contains ("App#render-process-gone") || recent.contains ("could not load renderer url"))
        return "Native Access could not display its window with this Wine version. Close it before trying a different "
               "runtime.";
    if (recent.contains ("UserDidNotGrantPermission"))
        return "Native Access could not install NTKDaemon. Close it and use Install service, then Status.";
    return {};
}

juce::Result PluginManager::run (const WindowsPlugins& windows, const WindowsPlugins::Runtime& runtime,
                                 const juce::String& action, const juce::File& installer, bool compatibility,
                                 const std::atomic<bool>& stopWatching, juce::String& message,
                                 const WindowsPlugins::Progress& progress) const
{
    const auto cmd = command (windows, runtime, action, installer, compatibility);
    if (cmd.isEmpty() && action != "rescan")
        return juce::Result::fail ("Cannot find the executable for " + name + ". Install it in the default folder.");
    if (action.startsWith ("install"))
        if (const auto problem = windows.getInstallerProblem (action == "install" ? installer : serviceInstaller);
            problem.isNotEmpty())
            return juce::Result::fail (problem);

    // Probe with the selected runtime first. A server from another Wine rejects the command. Do
    // not use stopWine here: that would also kill open plugins and other managers.
    core::ChildProcess probe;
    if (! probe.start (windows.wineCommand (runtime, { "cmd", "/c", "ver" }), 0))
        return juce::Result::fail ("Cannot start the selected Wine. Use Retest.");
    for (int i = 0; probe.isRunning(); ++i)
    {
        if (stopWatching || i >= 300)
        {
            probe.kill();
            return juce::Result::fail (stopWatching ? "Stopped checking Wine." : "Wine did not answer in 30 seconds.");
        }
        juce::Thread::sleep (100);
    }
    if (probe.getExitCode() != 0)
        return juce::Result::fail ("Wine could not open the Windows folder. Another Wine version may be using it. "
                                   "Close other managers and their services, then retry.");

    if (action == "rescan")
    {
        message = "Looking for Windows plugins in the standard folders.";
        return juce::Result::ok();
    }
    const bool query = action == "query";
    const auto log = windows.getPrefix().getChildFile (
        "drive_c/users/Public/Documents/Native Instruments/Logs/Native Access/native-access.log");
    const bool native = name == "Native Access" && action == "launch";
    const auto offset = native ? log.getSize() : 0;
    juce::String problem;
    core::ChildProcess process;
    if (stopWatching || ! process.start (cmd, query ? core::ChildProcess::wantStdOut : 0))
        return juce::Result::fail ("Could not start " + name + " (" + action + ").");
    // A daemon may live for the whole login. Only watch the selected task, never all prefix PIDs.
    for (int tick = 0; process.isRunning(); ++tick)
    {
        if (native && tick < 400 && tick % 6 == 0 && problem.isEmpty())
        {
            problem = startupProblem (log, offset);
            if (problem.isNotEmpty() && progress)
                progress (problem);
        }
        if (stopWatching)
        {
            message = "Stopped watching. Close the manager yourself, then click Rescan.";
            return juce::Result::ok();
        }
        juce::Thread::sleep (150);
    }
    if (native && problem.isEmpty())
        problem = startupProblem (log, offset);
    if (problem.isNotEmpty())
        return juce::Result::fail (problem);
    const auto code = process.getExitCode();
    const auto label = name + " (" + action + ")";
    if (code != 0)
        return juce::Result::fail (label + " returned code " + juce::String ((int)code) +
                                   (action == "install-service" ? ". Check service status before trying again."
                                    : action == "launch"        ? ". Try changing the graphics option."
                                                                : ". Check the installation and retry."));
    message = label + " finished.";
    if (query)
        for (const auto& line : juce::StringArray::fromLines (process.readAllProcessOutput()))
            if (line.trimStart().startsWith ("STATE"))
                message = "NTKDaemon " + line.trim();
    return juce::Result::ok();
}
} // namespace spinus::plugins
