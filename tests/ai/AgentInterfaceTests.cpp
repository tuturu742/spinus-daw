#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "session/CheckpointAudio.h"
#include "session/ProjectDocument.h"

#include "ai/AgentInterface.h"
#include "ai/ProjectContext.h"
#include "session/AgentCommandLine.h"
#include "session/AnalysisForAgents.h"
#include "session/EffectProfiles.h"
#include "session/InstrumentPresets.h"
#include "session/InstrumentProfiles.h"
#include "session/PluginPresets.h"
#include "plugins/DeviceList.h"
#include "plugins/PluginCatalog.h"
#include "plugins/SandboxList.h"
#include "plugins/clap/ClapPluginFormat.h"
#include "plugins/sandbox/SandboxPluginFormat.h"
#include "commands/CommandRegistry.h"
#include "engine/BundledDevices.h"
#include "engine/DeviceFactory.h"
#include "engine/EngineHost.h"
#include "engine/EngineAdapter.h"
#include "dsp/drums/DrumMachineProcessor.h"
#include "dsp/sampler/SamplerProcessor.h"
#include "session/Session.h"
#include "session/SoundIndex.h"
#include "ui/AgentInterfacePage.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <map>
#include <array>
#include <cstdlib>
#include <thread>

#if ! JUCE_WINDOWS
#include <sys/stat.h>
#endif

using namespace spinus;

namespace
{
struct TempFolder
{
    TempFolder()
        : root (juce::File::getSpecialLocation (juce::File::tempDirectory)
                    .getChildFile ("spinus-agents-test-" + juce::Uuid().toString()))
    {
        root.createDirectory();
    }
    ~TempFolder() { root.deleteRecursively(); }
    juce::File root;
};

juce::var object (std::initializer_list<std::pair<const char*, juce::var>> properties)
{
    auto* o = new juce::DynamicObject();
    for (auto& [name, value] : properties)
        o->setProperty (name, value);
    return juce::var (o);
}

/** A Spinus with the live interface, and a stand-in for the AI service's project harness: one tool, fake_tempo,
    whose "edit" sets the tempo to 140. */
struct Fixture
{
    TempFolder folder;
    EngineHost host { { .openAudioDevice = false, .pluginHost = juce::File (SPINUS_PLUGIN_HOST) } };
    Session session { host.getEngine(), makeDevices (host.getEngine()) };
    std::unique_ptr<ai::AgentInterface> agents;
    juce::var lastContext;
    bool music = true; // AI on, for the harness's stand-in
    // A stand-in for the project as files: the open project's folder, the Browser's projects, unsaved changes.
    juce::File openFolder = folder.root.getChildFile ("Song");
    juce::Array<juce::File> listed;
    juce::Array<juce::File> roots { folder.root.getChildFile ("Projects"), folder.root.getChildFile ("Mine") };
    bool unsaved = false;
    std::unique_ptr<ProjectDocument> document; // for the checkpoint tools; none until a test makes one
    juce::File savedTo { "/nowhere" };
    juce::var heard;               // what the AI service hears in a vocal (void: AI is off)
    juce::Array<juce::File> asked; // the songs given to analyze_song
    bool pluginScanning = false;   // the Browser's plugin scan, for problem_plugins
    juce::StringArray retriedPlugins;

    static std::unique_ptr<engine::DeviceFactory> makeDevices (tracktion::Engine& engine)
    {
        auto devices = std::make_unique<engine::DefaultDeviceFactory>();
        engine::registerBundledDevices (*devices, engine, {});
        return devices;
    }

    explicit Fixture (bool withHarness = true)
    {
        ai::AgentInterface::Host h;
        h.projectFolder = [this] { return openFolder; };
        h.projects = [this] { return listed; };
        h.unsavedChanges = [this] { return unsaved; };
        h.document = [this] { return document.get(); };
        h.newProjectsFolder = [this] { return folder.root.getChildFile ("Projects"); };
        h.projectFolders = [this] { return roots; };
        h.saveProject = [this] (const juce::File& to)
        {
            savedTo = to;
            if (to != juce::File())
                openFolder = to;
            unsaved = false;
            return juce::String();
        };
        h.openProject = [this] (const juce::File& project)
        {
            session.loadProject ({});
            openFolder = project;
            return juce::String();
        };
        h.newProject = [this]
        {
            session.loadProject ({});
            openFolder = juce::File();
            return juce::String();
        };
        h.listenToVocal = [this] (const juce::File& audio, const std::function<void (const juce::String&)>& done)
        {
            if (! heard.isObject())
                return done ("listening to a vocal needs Spinus's AI turned on (Options > AI)");
            session.getTuner().storeAnalysis (audio, heard);
            done ({});
        };
        h.sampleFolders = [] { return juce::Array<juce::File>(); };
        const auto songs = [this]
        {
            juce::Array<juce::var> list;
            for (const auto& song : asked)
                list.add (object ({ { "name", song.getFileName() }, { "state", "waiting" } }));
            return juce::var (list);
        };
        h.analyzeSong = [this, songs] (const juce::File& song)
        {
            asked.addIfNotAlreadyThere (song);
            return songs();
        };
        h.analysisProgress = songs;
        // A stand-in for the Browser's plugin scan: Try again takes the plugins off the list and "starts" a scan.
        h.pluginScanRunning = [this] { return pluginScanning; };
        h.retryProblemPlugins = [this] (const juce::StringArray& files)
        {
            retriedPlugins = files;
            session.getDeviceList().getCatalog()->forgetProblems (files);
            pluginScanning = true;
        };
        h.context = [] { return object ({ { "project", juce::var (new juce::DynamicObject()) } }); };
        if (withHarness)
        {
            h.listHarnessTools = [] (const auto& reply)
            {
                juce::Array<juce::var> tools;
                tools.add (object ({ { "name", "fake_tempo" }, { "description", "Sets the tempo to 140" } }));
                tools.add (object ({ { "name", "check" }, { "description", "Checks the song" } }));
                reply (tools, {});
            };
            h.callHarnessTool =
                [this] (const juce::String& tool, const juce::var&, const juce::var& context, const auto& reply)
            {
                lastContext = context;
                if (tool == "check") // it only reads
                    return reply (object ({ { "text", "checked" }, { "isError", false } }), {});
                juce::Array<juce::var> steps;
                steps.add (
                    object ({ { "command", "project.setTempo" }, { "parameters", object ({ { "bpm", 140 } }) } }));
                reply (object ({ { "text", tool + ": the tempo is 140" },
                                 { "isError", false },
                                 { "proposal", object ({ { "summary", "Tempo 140" }, { "steps", steps } }) } }),
                       {});
            };
            h.musicToolsOn = [this] { return music; };
        }
        agents = std::make_unique<ai::AgentInterface> (session, folder.root, std::move (h));
        agents->setPort (40000 + juce::Random::getSystemRandom().nextInt (20000));
    }

    struct Answer
    {
        int status = 0;
        juce::String session;
        juce::var json;
        juce::String body, contentType;
    };

    /** One request through handle(), as the server makes it, with the message loop run until it is answered. */
    Answer request (const juce::String& method, const juce::var& body, const juce::String& sessionId = {},
                    const juce::String& auth = "", const juce::String& origin = "",
                    const juce::String& accept = "application/json, text/event-stream")
    {
        juce::StringPairArray headers;
        headers.set ("authorization", auth.isNotEmpty() ? auth : "Bearer " + agents->getToken());
        headers.set ("accept", accept);
        if (sessionId.isNotEmpty())
            headers.set ("mcp-session-id", sessionId);
        if (origin.isNotEmpty())
            headers.set ("origin", origin);
        std::optional<ai::AgentInterface::HttpAnswer> got;
        agents->handle (method, headers, juce::JSON::toString (body),
                        [&] (const ai::AgentInterface::HttpAnswer& a) { got = a; });
        for (int i = 0; i < 4000 && ! got; ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        REQUIRE (got.has_value());
        const auto answer = got.value_or (ai::AgentInterface::HttpAnswer {});
        return { answer.status, answer.headers["Mcp-Session-Id"], juce::JSON::parse (answer.body), answer.body,
                 answer.headers["Content-Type"] };
    }

    /** Turns the interface on at a port it can listen on: a random one may be taken by another test, or reserved
        (Windows keeps blocks of ports for itself), so others are tried. */
    void listen()
    {
        agents->setEnabled (true);
        for (int i = 0; i < 20 && ! agents->isListening(); ++i)
            agents->setPort (40000 + juce::Random::getSystemRandom().nextInt (20000));
    }

    static juce::var rpc (const juce::String& method, const juce::var& params = juce::var (new juce::DynamicObject()))
    {
        return object ({ { "jsonrpc", "2.0" }, { "id", 1 }, { "method", method }, { "params", params } });
    }

    juce::String connect (const juce::String& name = "Test Agent")
    {
        const auto answer =
            request ("POST", rpc ("initialize", object ({ { "clientInfo", object ({ { "name", name } }) } })));
        REQUIRE (answer.status == 200);
        REQUIRE (answer.session.isNotEmpty());
        return answer.session;
    }

    juce::var call (const juce::String& sessionId, const juce::String& tool, const juce::var& arguments)
    {
        const auto answer =
            request ("POST", rpc ("tools/call", object ({ { "name", tool }, { "arguments", arguments } })), sessionId);
        REQUIRE (answer.status == 200);
        return answer.json["result"];
    }
};
} // namespace

TEST_CASE ("The live interface for agents is off until turned on, and needs its token", "[ai][agents]")
{
    Fixture f;
    CHECK_FALSE (f.agents->isEnabled());
    CHECK (f.request ("POST", Fixture::rpc ("initialize")).status == 403);

    f.listen();
    REQUIRE (f.agents->isListening());
    CHECK (f.agents->getToken().length() == 32);
    CHECK (f.request ("POST", Fixture::rpc ("initialize"), {}, "Bearer wrong").status == 401);
    // Web pages can't reach it (a browser sends its page's origin).
    CHECK (f.request ("POST", Fixture::rpc ("initialize"), {}, {}, "https://example.com").status == 403);
    // Everything but initialize needs the session it started.
    CHECK (f.request ("POST", Fixture::rpc ("tools/list")).status == 400);
    CHECK (f.request ("GET", juce::var()).status == 405);

    // The token is kept for this user only, and a new one locks the old one out.
    const auto settings = f.folder.root.getChildFile ("agent-interface.json");
    CHECK (juce::JSON::parse (settings.loadFileAsString())["token"] == f.agents->getToken());
    const auto old = f.agents->getToken();
    f.agents->newToken();
    CHECK (f.request ("POST", Fixture::rpc ("initialize"), {}, "Bearer " + old).status == 401);
    CHECK (f.agents->setupFor ("claude").contains ("--header \"Authorization: Bearer " + f.agents->getToken()));
    CHECK (f.agents->setupFor ("cursor").contains ("\"url\": \"http://127.0.0.1:"));
}

TEST_CASE ("An agent connects, changes the song at once, and its changes are undone together", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto before = f.session.getProject().settings.tempoBpm;
    const auto sessionId = f.connect();
    CHECK (f.agents->isAgentConnected());
    CHECK (f.agents->getAgentName() == "Test Agent");

    // Spinus's own tools and the harness's.
    const auto listed = f.request ("POST", Fixture::rpc ("tools/list"), sessionId).json["result"]["tools"];
    juce::StringArray names;
    for (auto& t : *listed.getArray())
        names.add (t["name"].toString());
    for (auto* name : { "song_summary", "run_commands", "command_help", "list_devices", "list_presets",
                        "preset_folders", "render", "undo_last", "learn_instrument", "fake_tempo" })
        CHECK (names.contains (name));
    CHECK ((bool)f.call (sessionId, "list_presets", object ({ { "device", 999 } }))["isError"]); // no such device
    CHECK ((bool)f.call (sessionId, "learn_instrument", object ({ { "device", 999 } }))["isError"]);

    // A command, done at once as one undo step.
    juce::Array<juce::var> steps;
    steps.add (object ({ { "command", "project.setTempo" }, { "parameters", object ({ { "bpm", 150 } }) } }));
    auto result = f.call (sessionId, "run_commands", object ({ { "summary", "Faster" }, { "steps", steps } }));
    INFO (juce::JSON::toString (result));
    CHECK_FALSE ((bool)result["isError"]);
    CHECK (f.session.getProject().settings.tempoBpm == Catch::Approx (150.0));
    CHECK (f.session.getHistory().getUndoDescriptions().strings.getLast() == "Agent: Faster");

    // A harness tool: its edit is done too, and it got the project.
    result = f.call (sessionId, "fake_tempo", juce::var (new juce::DynamicObject()));
    CHECK_FALSE ((bool)result["isError"]);
    CHECK (result["content"][0]["text"].toString().contains ("Done, as one undo step"));
    CHECK (f.lastContext.hasProperty ("project"));
    CHECK (f.session.getProject().settings.tempoBpm == Catch::Approx (140.0));
    CHECK (f.agents->getAgentChanges() == 2);

    // The agent can undo its own last change.
    result = f.call (sessionId, "undo_last", juce::var (new juce::DynamicObject()));
    CHECK (f.session.getProject().settings.tempoBpm == Catch::Approx (150.0));

    // The user undoes all of the agent's changes, and disconnects it: its session is over.
    f.agents->undoAgentChanges();
    CHECK (f.session.getProject().settings.tempoBpm == Catch::Approx (before));
    f.agents->disconnect();
    CHECK_FALSE (f.agents->isAgentConnected());
    CHECK (f.request ("POST", Fixture::rpc ("tools/list"), sessionId).status == 404);
}

TEST_CASE ("An agent's run_commands that changes many things is one undo step", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto sessionId = f.connect();
    const auto before = f.session.getProject();
    const auto steps = f.session.getHistory().getUndoDescriptions().size();

    juce::Array<juce::var> commands;
    commands.add (object ({ { "command", "project.setTempo" }, { "parameters", object ({ { "bpm", 96 } }) } }));
    commands.add (object ({ { "command", "pattern.add" }, { "parameters", object ({ { "name", "Verse" } }) } }));
    commands.add (object ({ { "command", "insert.add" }, { "parameters", object ({ { "name", "Keys" } }) } }));
    commands.add (object ({ { "command", "lane.add" }, { "parameters", object ({ { "name", "Keys" } }) } }));
    commands.add (
        object ({ { "command", "marker.add" }, { "parameters", object ({ { "at", 3840 }, { "name", "Drop" } }) } }));
    const auto result =
        f.call (sessionId, "run_commands", object ({ { "summary", "Set up a verse" }, { "steps", commands } }));
    INFO (juce::JSON::toString (result));
    REQUIRE_FALSE ((bool)result["isError"]);
    CHECK (f.session.getProject().patterns.size() == before.patterns.size() + 1);
    CHECK (f.session.getProject().playlist.markers.size() == 1);
    CHECK (f.session.getHistory().getUndoDescriptions().size() == steps + 1);

    REQUIRE (f.session.getHistory().undo());
    auto undone = f.session.getProject();
    undone.nextId = before.nextId; // IDs are never given back
    CHECK (undone == before);
}

TEST_CASE ("An agent's steps can't reach files outside the project and the sample folders", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto sessionId = f.connect();
    juce::Array<juce::var> steps;
    steps.add (
        object ({ { "command", "clip.addAudio" },
                  { "parameters",
                    object ({ { "lane", 1 }, { "file", "/etc/passwd" }, { "start", 0 }, { "length", 960 } }) } }));
    const auto result = f.call (sessionId, "run_commands", object ({ { "steps", steps } }));
    CHECK ((bool)result["isError"]);
    CHECK (result["content"][0]["text"].toString().contains ("outside the project"));
    CHECK (f.agents->getAgentChanges() == 0);

    // Nor by climbing out of the project from a relative path.
    steps.getReference (0).getProperty ("parameters", {}).getDynamicObject()->setProperty ("file", "../../secret.wav");
    const auto climbed = f.call (sessionId, "run_commands", object ({ { "steps", steps } }));
    CHECK ((bool)climbed["isError"]);
    CHECK (climbed["content"][0]["text"].toString().contains ("climbs out"));
}

TEST_CASE ("Without AI, the music tools say so and Spinus's own still work", "[ai][agents]")
{
    Fixture f (false);
    f.agents->setEnabled (true);
    const auto sessionId = f.connect();
    const auto result = f.call (sessionId, "write_part", object ({ { "part", "Bass" } }));
    CHECK ((bool)result["isError"]);
    CHECK (result["content"][0]["text"].toString().contains ("need AI turned on"));
    const auto summary = f.call (sessionId, "song_summary", juce::var (new juce::DynamicObject()));
    CHECK (juce::JSON::parse (summary["content"][0]["text"].toString()).hasProperty ("channels"));
}

TEST_CASE ("Each tool says whether it only reads, and ready-made requests start common jobs", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto started =
        f.request ("POST", Fixture::rpc ("initialize", object ({ { "clientInfo", object ({ { "name", "T" } }) } })));
    const auto& result = started.json["result"];
    CHECK (result["capabilities"].hasProperty ("prompts"));
    // The conventions come before the first call.
    CHECK (result["instructions"].toString().contains ("960 a quarter note"));
    CHECK (result["instructions"].toString().contains ("C5 = 60"));

    // Spinus's own tools: an agent's client can run the ones that only read without asking.
    const auto listed = f.request ("POST", Fixture::rpc ("tools/list"), started.session).json["result"]["tools"];
    std::map<juce::String, juce::var> hints;
    for (auto& t : *listed.getArray())
        hints[t["name"].toString()] = t["annotations"];
    CHECK ((bool)hints["song_summary"]["readOnlyHint"]);
    CHECK ((bool)hints["render"]["readOnlyHint"]);
    CHECK_FALSE ((bool)hints["run_commands"]["readOnlyHint"]);
    CHECK ((bool)hints["run_commands"]["destructiveHint"]);

    // The ready-made requests, with their arguments filled in.
    const auto prompts = f.request ("POST", Fixture::rpc ("prompts/list"), started.session).json["result"]["prompts"];
    REQUIRE (prompts.isArray());
    juce::StringArray names;
    for (auto& p : *prompts.getArray())
        names.add (p["name"].toString());
    CHECK (names == juce::StringArray ({ "start_song", "make_beat", "add_section", "check_mix", "shape_a_sound" }));
    const auto got =
        f.request (
             "POST",
             Fixture::rpc ("prompts/get", object ({ { "name", "add_section" },
                                                    { "arguments", object ({ { "section", "an 8-bar bridge" } }) } })),
             started.session)
            .json["result"];
    const auto said = got["messages"][0]["content"]["text"].toString();
    CHECK (said.startsWith ("Add an 8-bar bridge to the song open in Spinus, as you think best."));
    CHECK (got["messages"][0]["role"] == "user");
    CHECK (f.request ("POST", Fixture::rpc ("prompts/get", object ({ { "name", "nope" } })), started.session)
               .json.hasProperty ("error"));
}

TEST_CASE ("An agent hears what the user changed, and can't change the song over it unknowingly", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto sessionId = f.connect();
    const auto none = juce::var (new juce::DynamicObject());
    CHECK (f.call (sessionId, "what_changed", none)["content"][0]["text"].toString().startsWith ("Nothing"));

    juce::Array<juce::var> steps;
    steps.add (object ({ { "command", "project.setTempo" }, { "parameters", object ({ { "bpm", 150 } }) } }));
    const auto faster = object ({ { "summary", "Faster" }, { "steps", steps } });
    CHECK_FALSE ((bool)f.call (sessionId, "run_commands", faster)["isError"]);
    // Its own change isn't news to it.
    CHECK (f.call (sessionId, "what_changed", none)["content"][0]["text"].toString().startsWith ("Nothing"));

    // The user undoes it and changes the key.
    f.session.getHistory().undo();
    const auto setKey = [&f] (int tonic)
    {
        juce::String error;
        auto key = commands::CommandRegistry::get().create (
            "project.setKey", object ({ { "tonic", tonic }, { "scale", "minor" } }), error);
        REQUIRE (key != nullptr);
        REQUIRE (f.session.getHistory().perform (std::move (key)).wasOk());
    };
    setKey (9);
    const auto userStep = f.session.getHistory().getUndoDescriptions().strings.getLast();

    // The agent's next change is refused once, with what the user did; called again, it is done.
    auto result = f.call (sessionId, "run_commands", faster);
    const auto said = result["content"][0]["text"].toString();
    INFO (said);
    CHECK ((bool)result["isError"]);
    CHECK (said.contains ("The user made 1 change: \"" + userStep + "\""));
    CHECK (said.contains ("The user undid 1 step: \"yours: Faster\""));
    CHECK (f.session.getProject().settings.tempoBpm != Catch::Approx (150.0));
    CHECK_FALSE ((bool)f.call (sessionId, "run_commands", faster)["isError"]);
    CHECK (f.session.getProject().settings.tempoBpm == Catch::Approx (150.0));

    // The harness's tools that change the song too (by their annotations); looking at the song counts as seeing.
    f.request ("POST", Fixture::rpc ("tools/list"), sessionId);
    f.session.getHistory().undo();
    CHECK (f.call (sessionId, "what_changed", none)["content"][0]["text"].toString().contains ("undid 1 step"));
    setKey (4);
    CHECK ((bool)f.call (sessionId, "fake_tempo", none)["isError"]);
    CHECK_FALSE ((bool)f.call (sessionId, "fake_tempo", none)["isError"]);
    f.session.getHistory().undo();
    f.call (sessionId, "song_summary", none);
    CHECK_FALSE ((bool)f.call (sessionId, "fake_tempo", none)["isError"]);
}

TEST_CASE ("An agent plays a section for the user to hear, looped, and stops", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto sessionId = f.connect();
    juce::Array<juce::var> steps;
    steps.add (
        object ({ { "command", "marker.add" }, { "parameters", object ({ { "at", 0 }, { "name", "Intro" } }) } }));
    steps.add (object (
        { { "command", "marker.add" }, { "parameters", object ({ { "at", 8 * 3840 }, { "name", "Chorus" } }) } }));
    steps.add (object (
        { { "command", "marker.add" }, { "parameters", object ({ { "at", 16 * 3840 }, { "name", "Outro" } }) } }));
    REQUIRE_FALSE ((bool)f.call (sessionId, "run_commands", object ({ { "steps", steps } }))["isError"]);
    const auto undoSteps = f.session.getHistory().getUndoDescriptions().size();

    auto result = f.call (sessionId, "play", object ({ { "bars", "chorus" } }));
    INFO (juce::JSON::toString (result));
    CHECK_FALSE ((bool)result["isError"]);
    CHECK (f.session.getMode() == Session::Mode::song);
    const auto loopOf = [&f]
    {
        const auto loop = f.session.getLoopRegion (Session::Mode::song);
        return loop.has_value() ? std::pair (loop->start, loop->end) : std::pair<model::Ticks, model::Ticks> (-1, -1);
    };
    CHECK (loopOf() == std::pair<model::Ticks, model::Ticks> (8 * 3840, 16 * 3840));
    CHECK (f.call (sessionId, "play", object ({ { "bars", "9-12" } }))["isError"] == juce::var (false));
    CHECK (loopOf() == std::pair<model::Ticks, model::Ticks> (8 * 3840, 12 * 3840));
    CHECK ((bool)f.call (sessionId, "play", object ({ { "bars", "the bridge" } }))["isError"]);
    CHECK_FALSE ((bool)f.call (sessionId, "stop", juce::var (new juce::DynamicObject()))["isError"]);
    CHECK_FALSE (f.session.isPlaying());
    // Playing isn't a change to the song.
    CHECK (f.session.getHistory().getUndoDescriptions().size() == undoSteps);
}

TEST_CASE ("The live interface answers MCP over HTTP on 127.0.0.1", "[ai][agents]")
{
    Fixture f;
    f.listen();
    REQUIRE (f.agents->isListening());
    const auto port = f.agents->getPort();
    const auto token = f.agents->getToken();

    // A client on its own thread (the server answers on the message thread, which this one keeps running).
    juce::String reply;
    std::atomic<bool> done { false };
    std::thread client (
        [&]
        {
            juce::StreamingSocket socket;
            if (socket.connect ("127.0.0.1", port, 5000))
            {
                const juce::String body = R"({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})";
                const auto request = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer " + token +
                                     "\r\nContent-Type: application/json\r\nContent-Length: " +
                                     juce::String ((int)body.getNumBytesAsUTF8()) + "\r\n\r\n" + body;
                socket.write (request.toRawUTF8(), (int)request.getNumBytesAsUTF8());
                char buffer[4096];
                while (socket.waitUntilReady (true, 5000) == 1)
                {
                    const auto n = socket.read (buffer, (int)sizeof (buffer), false);
                    if (n <= 0)
                        break;
                    reply += juce::String::fromUTF8 (buffer, n);
                }
            }
            done = true;
        });
    for (int i = 0; i < 2000 && ! done; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    client.join();
    INFO (reply);
    CHECK (reply.startsWith ("HTTP/1.1 200 OK"));
    CHECK (reply.contains ("Mcp-Session-Id: "));
    CHECK (reply.contains ("\"serverInfo\""));
    CHECK (f.agents->isAgentConnected());
}

TEST_CASE ("Options > AI > Coding agents shows how to set an agent up, and who is connected", "[ui][agents]")
{
    Fixture f;
    ui::AgentInterfacePage page (*f.agents);
    page.setSize (640, 600);
    CHECK (page.getStatusText().startsWith ("Off"));
    CHECK (page.getSetupText ("claude").isEmpty());

    page.getOnOff().setToggleState (true, juce::sendNotificationSync);
    page.refresh();
    CHECK (f.agents->isEnabled());
    CHECK (page.getStatusText().contains ("No agent connected"));
    CHECK (page.getSetupText ("claude").contains (f.agents->getToken()));
    CHECK (page.getSetupText ("codex").contains ("[mcp_servers.spinus]"));

    f.connect();
    page.refresh();
    CHECK (page.getStatusText().startsWith ("Test Agent is connected"));
    page.getOnOff().setToggleState (false, juce::sendNotificationSync);
    CHECK_FALSE (f.agents->isAgentConnected());
}

TEST_CASE ("A port given at start is used for that run and never saved", "[ai][agents][ui]")
{
    Fixture f;
    TempFolder settings;
    const auto file = settings.root.getChildFile ("agent-interface.json");
    const auto saved = [&file] { return juce::JSON::parse (file.loadFileAsString()); };
    REQUIRE (file.replaceWithText (R"({"enabled": false, "port": 41234, "token": "the-saved-token"})"));

    // The option, else the variable; the option wins; anything that is no port is refused.
    juce::String error;
    CHECK (cli::agentPortAtStart ({ "--agent-port", "50123" }, "50999", error) == 50123);
    CHECK (cli::agentPortAtStart ({ "Song.spn" }, "50999", error) == 50999);
    CHECK (cli::agentPortAtStart ({ "Song.spn" }, {}, error) == 0);
    CHECK (error.isEmpty());
    CHECK (cli::unknownOption ({ "--agent-port", "50123" }).isEmpty());
    CHECK (cli::agentPortAtStart ({ "--agent-port", "80" }, {}, error) == 0);
    CHECK (error == "--agent-port needs a port from 1024 to 65535, not \"80\"");
    error.clear();
    CHECK (cli::agentPortAtStart ({}, "seven", error) == 0);
    CHECK (error.startsWith ("SPINUS_AGENT_PORT needs a port"));
    error.clear();
    CHECK (cli::agentPortAtStart ({ "--agent-port" }, {}, error) == 0);
    CHECK (error.isNotEmpty());

    const auto port = 40000 + juce::Random::getSystemRandom().nextInt (20000);
    {
        // On at the port given, with the saved token, though the file says off at another port.
        ai::AgentInterface second (f.session, settings.root, {}, port);
        CHECK (second.isEnabled());
        CHECK (second.getPort() == port);
        CHECK (second.isPortSetAtStart());
        CHECK (second.getToken() == "the-saved-token");
        CHECK (second.setupFor ("claude").contains ("127.0.0.1:" + juce::String (port) + "/mcp"));
        // If another program has the port, the usual words say so.
        if (! second.isListening())
            CHECK (second.getProblem() == "Port " + juce::String (port) + " is in use; choose another.");

        // Options shows the port in use, says where it came from, and doesn't let it be changed.
        ui::AgentInterfacePage page (second);
        page.setSize (640, 600);
        CHECK (page.getStatusText().contains ("The port was set when this Spinus started"));
        second.setPort (port + 1);
        CHECK (second.getPort() == port);

        // Whatever is saved meanwhile (a new token, the switch), the file keeps its own port and switch.
        second.newToken();
        second.setEnabled (false);
        second.setEnabled (true);
        CHECK (saved()["token"].toString() == second.getToken());
        CHECK (second.getToken() != "the-saved-token");
        CHECK_FALSE ((bool)saved()["enabled"]);
        CHECK ((int)saved()["port"] == 41234);
    }
    // The user's own Spinus, started as usual, is as it was: off, at its port.
    ai::AgentInterface usual (f.session, settings.root, {});
    CHECK_FALSE (usual.isEnabled());
    CHECK (usual.getPort() == 41234);
    CHECK_FALSE (usual.isPortSetAtStart());

    // With no token saved yet, the run makes one and saves it (every Spinus on these settings shares it), still
    // without its port or switch.
    TempFolder fresh;
    {
        ai::AgentInterface first (f.session, fresh.root, {}, port);
        CHECK (first.getToken().isNotEmpty());
        const auto kept = juce::JSON::parse (fresh.root.getChildFile ("agent-interface.json").loadFileAsString());
        CHECK (kept["token"].toString() == first.getToken());
        CHECK_FALSE ((bool)kept["enabled"]);
        CHECK ((int)kept["port"] == ai::AgentInterface::defaultPort);
    }
}

namespace
{
juce::var none() { return juce::var (new juce::DynamicObject()); }

juce::var stepsOf (std::initializer_list<juce::var> steps)
{
    juce::Array<juce::var> list;
    for (auto& s : steps)
        list.add (s);
    return object ({ { "steps", list } });
}

juce::var command (const juce::String& name, const juce::var& parameters, const juce::String& as = {})
{
    auto step = object ({ { "command", name }, { "parameters", parameters } });
    if (as.isNotEmpty())
        step.getDynamicObject()->setProperty ("as", as);
    return step;
}

juce::var tempo (int bpm) { return stepsOf ({ command ("project.setTempo", object ({ { "bpm", bpm } })) }); }

juce::String said (const juce::var& result) { return result["content"][0]["text"].toString(); }
} // namespace

TEST_CASE ("Agents each keep their own session, and the undo point stays with the first", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto before = f.session.getProject().settings.tempoBpm;
    const auto first = f.connect ("claude-code");
    REQUIRE_FALSE ((bool)f.call (first, "run_commands", tempo (150))["isError"]);

    // A second agent (or the first one starting again) doesn't end the first one's session.
    const auto second = f.connect ("cursor");
    CHECK (second != first);
    CHECK (f.agents->getAgentName() == "claude-code and cursor");
    CHECK (f.agents->getAgentCount() == 2);
    CHECK (f.request ("POST", Fixture::rpc ("tools/list"), first).status == 200);

    // Each hears of the other's changes, as another agent's.
    REQUIRE_FALSE ((bool)f.call (second, "run_commands", tempo (160))["isError"]);
    const auto refused = f.call (first, "run_commands", tempo (170));
    CHECK ((bool)refused["isError"]);
    CHECK (said (refused).contains ("Another agent made 1 change"));
    CHECK_FALSE ((bool)f.call (first, "run_commands", tempo (170))["isError"]);
    CHECK (f.agents->getAgentChanges() == 3);
    // undo_last undoes only the agent's own last step.
    CHECK ((bool)f.call (second, "undo_last", none())["isError"]);

    // DELETE ends one session; the other goes on.
    CHECK (f.request ("DELETE", juce::var(), second).status == 200);
    const auto gone = f.request ("POST", Fixture::rpc ("tools/list"), second);
    CHECK (gone.status == 404);
    CHECK (gone.json["error"]["message"].toString().contains ("ended"));
    CHECK (f.agents->getAgentName() == "claude-code");

    // A new session while one is open keeps the undo point: Undo the agent's changes goes back to the start.
    const auto again = f.connect ("claude-code");
    REQUIRE_FALSE ((bool)f.call (again, "run_commands", tempo (180))["isError"]);
    f.agents->undoAgentChanges();
    CHECK (f.session.getProject().settings.tempoBpm == Catch::Approx (before));

    // Disconnect ends them all, and says so.
    f.agents->disconnect();
    const auto after = f.request ("POST", Fixture::rpc ("tools/list"), again);
    CHECK (after.status == 404);
    CHECK (after.json["error"]["message"].toString().contains ("Disconnect"));
}

TEST_CASE ("An agent's undo_last isn't news to it", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto id = f.connect();
    REQUIRE_FALSE ((bool)f.call (id, "run_commands", tempo (150))["isError"]);
    REQUIRE_FALSE ((bool)f.call (id, "run_commands", tempo (160))["isError"]);
    REQUIRE_FALSE ((bool)f.call (id, "undo_last", none())["isError"]);
    CHECK (f.session.getProject().settings.tempoBpm == Catch::Approx (150.0));
    CHECK (said (f.call (id, "what_changed", none())).startsWith ("Nothing"));
    const auto next = f.call (id, "run_commands", tempo (170));
    INFO (said (next));
    CHECK_FALSE ((bool)next["isError"]);
}

TEST_CASE ("Another project opened while an agent works: it is told, and the undo point starts again", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto id = f.connect();
    REQUIRE_FALSE ((bool)f.call (id, "run_commands", tempo (150))["isError"]);

    f.session.loadProject ({}); // File > New, or another project opened
    for (int i = 0; i < 10; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    CHECK (f.agents->isAgentConnected());
    CHECK (f.agents->getAgentChanges() == 0);
    CHECK (said (f.call (id, "what_changed", none())).contains ("opened another project"));
    CHECK (said (f.call (id, "what_changed", none())).startsWith ("Nothing"));

    // A change before it looked is refused once with that news.
    f.session.loadProject ({});
    const auto refused = f.call (id, "run_commands", tempo (130));
    CHECK ((bool)refused["isError"]);
    CHECK (said (refused).contains ("opened another project"));
    REQUIRE_FALSE ((bool)f.call (id, "run_commands", tempo (130))["isError"]);
    CHECK (f.agents->getAgentChanges() == 1);
    // Undo the agent's changes stops at the new project's start.
    f.agents->undoAgentChanges();
    CHECK (f.session.getHistory().getUndoDescriptions().isEmpty());
    CHECK ((bool)f.call (id, "undo_last", none())["isError"]);
}

TEST_CASE ("An agent saves the project, starts a new one, and opens one the Browser lists, never over unsaved work",
           "[ai][agents]")
{
    Fixture f;
    const auto other = f.folder.root.getChildFile ("Mine/Other");
    f.listed = { f.openFolder, other };
    f.agents->setEnabled (true);
    const auto id = f.connect();

    const auto answer = juce::JSON::parse (said (f.call (id, "list_projects", none())));
    CHECK (answer["folders"].size() == 2);
    CHECK (answer["folders"][1].toString() == f.roots[1].getFullPathName());
    const auto& list = answer["projects"];
    REQUIRE (list.size() == 2);
    CHECK (list[0]["name"].toString() == "Song");
    CHECK ((bool)list[0]["open"]);
    CHECK_FALSE ((bool)list[1]["open"]);
    CHECK (juce::JSON::parse (said (f.call (
               id, "list_projects", object ({ { "find", "oth" } }))))["projects"][0]["name"] == juce::var ("Other"));

    // Unsaved changes: neither opening nor a new project throws them away.
    f.unsaved = true;
    for (const auto& [tool, arguments] :
         { std::pair { "open_project", object ({ { "project", "Other" } }) }, std::pair { "new_project", none() } })
    {
        const auto refused = f.call (id, tool, arguments);
        CHECK ((bool)refused["isError"]);
        CHECK (said (refused).contains ("save_project first"));
    }
    CHECK (f.openFolder.getFileName() == "Song");

    // Saved where it is, then the other project opens; the agent's next change isn't refused as news.
    CHECK (said (f.call (id, "save_project", none())).startsWith ("Saved"));
    CHECK (f.savedTo == juce::File());

    // Under another name it is saved as a new project (File > Save as), which is then the open one: in the
    // Browser's first folder of projects, since this one is in none of them. Under its own name it is a plain
    // save; a name that is taken is refused.
    const auto projects = f.folder.root.getChildFile ("Projects");
    const auto copy = f.call (id, "save_project", object ({ { "name", "Song v2" } }));
    CHECK (said (copy).startsWith ("Saved as a new project"));
    CHECK (said (copy).contains ("stays as it was last saved"));
    CHECK (f.savedTo == projects.getChildFile ("Song v2"));
    CHECK (f.openFolder == projects.getChildFile ("Song v2"));
    CHECK_FALSE (
        said (f.call (id, "save_project", object ({ { "name", "Song v2" } }))).startsWith ("Saved as a new project"));
    CHECK (f.savedTo == juce::File());
    REQUIRE (projects.getChildFile ("Song v3").createDirectory());
    CHECK ((bool)f.call (id, "save_project", object ({ { "name", "Song v3" } }))["isError"]);
    CHECK (f.openFolder == projects.getChildFile ("Song v2"));
    // A folder alone: the same name, there. Another name then: beside it, in that folder.
    CHECK_FALSE ((bool)f.call (id, "save_project", object ({ { "folder", "Album" } }))["isError"]);
    CHECK (f.savedTo == projects.getChildFile ("Album/Song v2"));
    CHECK_FALSE ((bool)f.call (id, "save_project", object ({ { "name", "Song v4" } }))["isError"]);
    CHECK (f.savedTo == projects.getChildFile ("Album/Song v4"));
    CHECK ((bool)f.call (id, "save_project", object ({ { "name", "x" }, { "folder", "/tmp" } }))["isError"]);
    CHECK ((bool)f.call (id, "open_project", object ({ { "project", "Missing" } }))["isError"]);
    CHECK (said (f.call (id, "open_project", object ({ { "project", "other" } }))).startsWith ("Opened Other"));
    CHECK (f.openFolder == other);
    CHECK_FALSE ((bool)f.call (id, "run_commands", tempo (150))["isError"]);

    // A new project needs a name to be saved, one that can be a folder's and isn't taken.
    f.unsaved = false;
    CHECK (said (f.call (id, "new_project", none())).startsWith ("Started a new"));
    CHECK (f.openFolder == juce::File());
    CHECK ((bool)f.call (id, "save_project", none())["isError"]);
    CHECK ((bool)f.call (id, "save_project", object ({ { "name", "a/b" } }))["isError"]);
    REQUIRE (f.folder.root.getChildFile ("Projects/Taken").createDirectory());
    CHECK ((bool)f.call (id, "save_project", object ({ { "name", "Taken" } }))["isError"]);
    CHECK_FALSE ((bool)f.call (id, "save_project", object ({ { "name", "New Song" } }))["isError"]);
    CHECK (f.savedTo == f.folder.root.getChildFile ("Projects/New Song"));

    // Or in a folder of projects the Browser has, or a new folder in one (an album), never outside them.
    const auto saveIn = [&] (const juce::String& where)
    {
        f.openFolder = juce::File();
        return f.call (id, "save_project", object ({ { "name", "Cue 1" }, { "folder", where } }));
    };
    CHECK_FALSE ((bool)saveIn ("Ashen Vigil/Act 1")["isError"]);
    CHECK (f.savedTo == f.folder.root.getChildFile ("Projects/Ashen Vigil/Act 1/Cue 1"));
    CHECK_FALSE ((bool)saveIn (f.roots[1].getFullPathName())["isError"]);
    CHECK (f.savedTo == f.folder.root.getChildFile ("Mine/Cue 1"));
    CHECK_FALSE ((bool)saveIn (f.roots[1].getChildFile ("Album").getFullPathName())["isError"]);
    CHECK (f.savedTo == f.folder.root.getChildFile ("Mine/Album/Cue 1"));
    f.savedTo = juce::File ("/nowhere");
    REQUIRE (f.folder.root.getChildFile ("Mine/Other/Other.spn").create());
    for (const auto& where :
         { f.folder.root.getChildFile ("Elsewhere").getFullPathName(), juce::String ("../Elsewhere"),
           f.roots[0].getFullPathName() + "/../Elsewhere", juce::String ("a/b/c/d/e"), juce::String (".hidden"),
           f.folder.root.getChildFile ("Mine/Other/In").getFullPathName() })
    {
        INFO (where);
        CHECK ((bool)saveIn (where)["isError"]);
    }
    CHECK (f.savedTo == juce::File ("/nowhere"));

    // The client is told opening and starting replace the open project.
    const auto tools = f.request ("POST", Fixture::rpc ("tools/list"), id).json["result"]["tools"];
    std::map<juce::String, juce::var> hints;
    for (auto& t : *tools.getArray())
        hints[t["name"].toString()] = t["annotations"];
    CHECK ((bool)hints["list_projects"]["readOnlyHint"]);
    CHECK ((bool)hints["open_project"]["destructiveHint"]);
    CHECK ((bool)hints["new_project"]["destructiveHint"]);
    CHECK_FALSE ((bool)hints["save_project"]["destructiveHint"]);
}

TEST_CASE ("play finds sections past the last clip, before the first marker, and of the same name", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto id = f.connect();
    constexpr int bar = 3840;
    // Marked before any part is written, as the start_song request does.
    REQUIRE_FALSE ((bool)f.call (
        id, "run_commands",
        stepsOf ({ command ("marker.add", object ({ { "at", 4 * bar }, { "name", "Chorus" } })),
                   command ("marker.add", object ({ { "at", 8 * bar }, { "name", "Verse" } })),
                   command ("marker.add", object ({ { "at", 12 * bar }, { "name", "Chorus" } })) }))["isError"]);
    const auto loopOf = [&f]
    {
        const auto loop = f.session.getLoopRegion (Session::Mode::song);
        return loop.has_value() ? std::pair (loop->start, loop->end) : std::pair<model::Ticks, model::Ticks> (-1, -1);
    };
    CHECK_FALSE ((bool)f.call (id, "play", object ({ { "bars", "Start" } }))["isError"]);
    CHECK (loopOf() == std::pair<model::Ticks, model::Ticks> (0, 4 * bar));
    CHECK_FALSE ((bool)f.call (id, "play", object ({ { "bars", "chorus" } }))["isError"]);
    CHECK (loopOf() == std::pair<model::Ticks, model::Ticks> (4 * bar, 8 * bar));
    // The last section, with nothing in it yet: a bar.
    const auto second = f.call (id, "play", object ({ { "bars", "Chorus 2" } }));
    INFO (said (second));
    CHECK_FALSE ((bool)second["isError"]);
    CHECK (loopOf() == std::pair<model::Ticks, model::Ticks> (12 * bar, 13 * bar));
    const auto wrong = f.call (id, "play", object ({ { "bars", "Bridge" } }));
    CHECK ((bool)wrong["isError"]);
    CHECK (said (wrong).contains ("Chorus 2"));
    f.call (id, "stop", none());
}

TEST_CASE ("render measures each section, the part before the first marker too, in short numbers",
           "[ai][agents][audio]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto id = f.connect();
    const auto made = f.call (
        id, "run_commands",
        stepsOf (
            { command (
                  "channel.add",
                  object ({ { "name", "Bass" },
                            { "instrument", object ({ { "kind", "stock" }, { "stockType", "spinus.3x-osc" } }) } }),
                  "bass"),
              command ("pattern.add", object ({ { "name", "Loop" }, { "length", 3840 } }), "loop"),
              command (
                  "pattern.setNotes",
                  object ({ { "pattern", "$loop.pattern" },
                            { "channel", "$bass.channel" },
                            { "notes",
                              juce::Array<juce::var> { object (
                                  { { "start", 0 }, { "length", 3600 }, { "pitch", 45 }, { "velocity", 0.8 } }) } } })),
              command ("lane.add", object ({ { "name", "Music" } }), "lane"),
              command ("clip.addPattern",
                       object ({ { "lane", "$lane.lane" }, { "pattern", "$loop.pattern" }, { "start", 0 } })),
              command ("clip.addPattern",
                       object ({ { "lane", "$lane.lane" }, { "pattern", "$loop.pattern" }, { "start", 3840 } })),
              command ("marker.add", object ({ { "at", 3840 }, { "name", "Verse" } })) }));
    INFO (said (made));
    REQUIRE_FALSE ((bool)made["isError"]);
    const auto rendered = f.call (id, "render", none());
    INFO (said (rendered));
    REQUIRE_FALSE ((bool)rendered["isError"]);
    const auto numbers = juce::JSON::parse (said (rendered));
    REQUIRE (numbers["sections"].size() == 2);
    CHECK (numbers["sections"][0]["name"] == "Start");
    CHECK (numbers["sections"][1]["name"] == "Verse");
    CHECK_FALSE (said (rendered).contains ("9999"));
    CHECK_FALSE (said (rendered).contains ("0000"));
    // What an agent cannot hear: the mix's tone, width and range.
    CHECK (numbers["mix"]["tone"].hasProperty ("sub"));
    CHECK (numbers["mix"].hasProperty ("width"));
    CHECK (numbers["mix"].hasProperty ("rangeLu"));

    // With stems: each part's level against the mix and its own tone.
    const auto withStems = f.call (id, "render", object ({ { "stems", true } }));
    INFO (said (withStems));
    REQUIRE_FALSE ((bool)withStems["isError"]);
    const auto stems = juce::JSON::parse (said (withStems))["stems"];
    REQUIRE (stems.size() >= 1);
    CHECK (stems[0].hasProperty ("level"));
    CHECK (stems[0]["tone"].hasProperty ("mid"));

    // A reference that isn't an analyzed song is said before anything is rendered.
    const auto unknown = f.call (id, "render", object ({ { "reference", "No Such Song" } }));
    CHECK ((bool)unknown["isError"]);
    CHECK (said (unknown).contains ("No analyzed song is called"));
}

TEST_CASE ("An agent is told when an instrument does not play what is written: its sound, its tuning, its notes",
           "[ai][agents][audio][songchecks]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto id = f.connect();
    const auto osc = object ({ { "kind", "stock" }, { "stockType", "spinus.3x-osc" } });
    juce::Array<juce::var> lead, pad;
    for (int bar = 0; bar < 4; ++bar)
    {
        lead.add (object ({ { "start", bar * 3840 }, { "length", 3800 }, { "pitch", 64 }, { "velocity", 0.8 } }));
        pad.add (object ({ { "start", bar * 3840 }, { "length", 3800 }, { "pitch", 60 }, { "velocity", 0.8 } }));
    }
    // A preset loaded, and with it a transposition of 3 semitones (the synth's own setting, as a preset's capo
    // would be): the answer says so, as the preset's result.
    const auto made = f.call (
        id, "run_commands",
        stepsOf (
            { command ("channel.add", object ({ { "name", "Lead" }, { "instrument", osc } }), "lead"),
              command ("channel.add", object ({ { "name", "Pad" }, { "instrument", osc } }), "pad"),
              command ("device.loadPreset", object ({ { "device", "$lead.device" }, { "preset", "Default" } })),
              command ("device.loadPreset", object ({ { "device", "$pad.device" }, { "preset", "Default" } })),
              command ("device.setParameters",
                       object ({ { "device", "$lead.device" },
                                 { "text", object ({ { "Osc 1 Coarse", "3 st" }, { "Osc 1 Fine", "22 ct" } }) } })),
              command ("pattern.add", object ({ { "name", "Tune" }, { "length", 15360 } }), "tune"),
              command ("pattern.setNotes",
                       object ({ { "pattern", "$tune.pattern" }, { "channel", "$lead.channel" }, { "notes", lead } })),
              command ("pattern.setNotes",
                       object ({ { "pattern", "$tune.pattern" }, { "channel", "$pad.channel" }, { "notes", pad } })),
              command ("lane.add", object ({ { "name", "Music" } }), "lane"),
              command ("clip.addPattern",
                       object ({ { "lane", "$lane.lane" }, { "pattern", "$tune.pattern" }, { "start", 0 } })) }));
    INFO (said (made));
    REQUIRE_FALSE ((bool)made["isError"]);
    CHECK (said (made).startsWith ("Done, as one undo step."));
    CHECK (said (made).contains ("Lead (device "));
    CHECK (said (made).contains ("this sound plays 3 semitones above its keys"));
    CHECK (said (made).contains ("cents sharp"));
    CHECK_FALSE (said (made).contains ("Pad (device")); // it plays at its keys: nothing to say

    // The summary keeps what was heard, for the channel and under lookAt (never under problems).
    const auto summary = juce::JSON::parse (said (f.call (id, "song_summary", none())));
    CHECK ((int)summary["channels"][0]["sound"]["semitones"] == 3);
    CHECK ((int)summary["channels"][1]["sound"]["semitones"] == 0);
    CHECK (juce::JSON::toString (summary["lookAt"]).contains ("Lead: this sound plays 3 semitones above its keys"));
    CHECK (summary["problems"].size() == 0);

    // A render with stems hears the lead's tuning against the pad's.
    const auto rendered = f.call (id, "render", object ({ { "stems", true } }));
    INFO (said (rendered));
    REQUIRE_FALSE ((bool)rendered["isError"]);
    const auto numbers = juce::JSON::parse (said (rendered));
    REQUIRE (numbers["stems"].size() == 2);
    CHECK (std::abs ((double)numbers["stems"][0]["tuningCents"] - 22.0) < 4.0);
    CHECK (std::abs ((double)numbers["stems"][1]["tuningCents"]) < 4.0);
    REQUIRE (numbers["tuning"].size() == 1);
    CHECK (numbers["tuning"][0].toString().startsWith ("Lead sounds 2"));
    CHECK (numbers["tuning"][0].toString().contains ("cents sharp of the other parts"));

    // check is given Spinus's findings and the render's tuning, to say with its own.
    const auto checked = f.call (id, "check", none());
    REQUIRE_FALSE ((bool)checked["isError"]);
    CHECK (juce::JSON::toString (f.lastContext["songChecks"]).contains ("this sound plays 3 semitones above its keys"));
    CHECK (f.lastContext["measured"]["tuning"].size() == 1);
}

TEST_CASE ("list_presets on Spinus's own devices says why there are none", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto id = f.connect();
    REQUIRE_FALSE ((bool)f.call (
        id, "run_commands",
        stepsOf ({ command (
            "channel.add",
            object ({ { "name", "Drums" },
                      { "instrument",
                        object ({ { "kind", "stock" }, { "stockType", "spinus.drum-machine" } }) } })) }))["isError"]);
    const auto& instrument = f.session.getProject().channels.back().instrument;
    REQUIRE (instrument.has_value());
    const auto device = (int)instrument.value().id.value;
    const auto listed = f.call (id, "list_presets", object ({ { "device", device } }));
    INFO (said (listed));
    CHECK_FALSE ((bool)listed["isError"]);
    CHECK (said (listed).contains ("device.setParameters"));
    CHECK ((bool)f.call (id, "list_presets", object ({ { "device", 999 } }))["isError"]);
}

TEST_CASE ("preset_folders tells Spinus where a plugin keeps its preset files", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto id = f.connect();
    // A plugin that is not on this computer is still a device of the song; and a device of Spinus's own.
    REQUIRE_FALSE ((bool)f.call (
        id, "run_commands",
        stepsOf (
            { command ("channel.add",
                       object ({ { "name", "Guitar" },
                                 { "instrument",
                                   object ({ { "kind", "plugin" },
                                             { "plugin", object ({ { "format", "VST3" },
                                                                   { "name", "Some Guitar" },
                                                                   { "manufacturer", "Someone" },
                                                                   { "fileOrIdentifier", "/nowhere/SomeGuitar.vst3" },
                                                                   { "uniqueId", 4242 } }) } }) } })),
              command (
                  "channel.add",
                  object ({ { "name", "Drums" },
                            { "instrument", object ({ { "kind", "stock" },
                                                      { "stockType", "spinus.drum-machine" } }) } })) }))["isError"]);
    const auto& channels = f.session.getProject().channels;
    const auto plugin = (int)channels[channels.size() - 2].instrument.value().id.value;
    const auto stock = (int)channels.back().instrument.value().id.value;

    const auto none = f.call (id, "preset_folders", object ({ { "device", plugin } }));
    INFO (said (none));
    CHECK_FALSE ((bool)none["isError"]);
    CHECK (said (none).contains ("No folder is chosen"));

    const auto folder = juce::File::createTempFile ("presets");
    REQUIRE (folder.createDirectory());
    for (auto* name : { "Clean.somestate", "Crunch.somestate" })
        REQUIRE (folder.getChildFile (name).replaceWithText ("<STATE/>"));
    const auto added =
        f.call (id, "preset_folders", object ({ { "device", plugin }, { "add", folder.getFullPathName() } }));
    INFO (said (added));
    CHECK_FALSE ((bool)added["isError"]);
    // (Its name: in the answer's JSON a Windows path has its backslashes doubled.)
    CHECK (said (added).contains (folder.getFileName()));
    CHECK (said (added).contains ("\"presetFiles\": 2"));
    // It is kept for the plugin: a later call sees it.
    CHECK (said (f.call (id, "preset_folders", object ({ { "device", plugin } }))).contains (folder.getFileName()));

    const auto removed =
        f.call (id, "preset_folders", object ({ { "device", plugin }, { "remove", folder.getFullPathName() } }));
    CHECK (said (removed).contains ("No folder is chosen"));
    folder.deleteRecursively();

    CHECK ((bool)f.call (id, "preset_folders",
                         object ({ { "device", plugin }, { "add", "/no/such/folder" } }))["isError"]);
    CHECK ((bool)f.call (id, "preset_folders", object ({ { "device", stock } }))["isError"]);
    CHECK ((bool)f.call (id, "preset_folders", object ({ { "device", 999 } }))["isError"]);
}

TEST_CASE ("run_commands takes \"as\" labels, and says how to name earlier steps", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto id = f.connect();
    const auto labelled = f.call (
        id, "run_commands",
        stepsOf (
            { command (
                  "channel.add",
                  object ({ { "name", "Bass" },
                            { "instrument", object ({ { "kind", "stock" }, { "stockType", "spinus.3x-osc" } }) } }),
                  "bass"),
              command ("device.loadPreset", object ({ { "device", "$bass.device" }, { "preset", "Reese Bass" } })) }));
    INFO (said (labelled));
    CHECK_FALSE ((bool)labelled["isError"]);
    const auto unknown =
        f.call (id, "run_commands",
                stepsOf ({ command ("device.loadPreset",
                                    object ({ { "device", "$nope.device" }, { "preset", "Reese Bass" } })) }));
    CHECK ((bool)unknown["isError"]);
    CHECK (said (unknown).contains ("\"as\" label"));
    // Steps sent as text are read; text that isn't steps says what steps are.
    CHECK_FALSE ((bool)f.call (
        id, "run_commands",
        object ({ { "steps", R"([{"command": "project.setTempo", "parameters": {"bpm": 99}}])" } }))["isError"]);
    const auto text = f.call (id, "run_commands", object ({ { "steps", "make it faster" } }));
    CHECK (said (text).contains ("list of steps"));
    // Arguments that aren't an object.
    const auto bad = f.request (
        "POST", Fixture::rpc ("tools/call", object ({ { "name", "song_summary" }, { "arguments", 3 } })), id);
    CHECK ((bool)bad.json["result"]["isError"]);
}

TEST_CASE ("The live interface checks origins exactly, negotiates the version, and reads chunked bodies",
           "[ai][agents]")
{
    using ai::AgentInterface;
    CHECK (AgentInterface::isLocalOrigin (""));
    CHECK (AgentInterface::isLocalOrigin ("http://localhost"));
    CHECK (AgentInterface::isLocalOrigin ("http://127.0.0.1:6274"));
    CHECK (AgentInterface::isLocalOrigin ("http://[::1]:3000"));
    CHECK_FALSE (AgentInterface::isLocalOrigin ("http://localhost.evil.example"));
    CHECK_FALSE (AgentInterface::isLocalOrigin ("http://127.0.0.1.evil.example"));
    CHECK_FALSE (AgentInterface::isLocalOrigin ("http://localhost:80@evil.example"));
    CHECK_FALSE (AgentInterface::isLocalOrigin ("http://localhost:x"));
    CHECK_FALSE (AgentInterface::isLocalOrigin ("null"));

    Fixture f;
    f.agents->setEnabled (true);
    CHECK (f.request ("POST", Fixture::rpc ("initialize"), {}, {}, "http://localhost.evil.example").status == 403);
    CHECK (f.request ("POST", Fixture::rpc ("initialize"), {}, {}, "http://localhost:6274").status == 200);

    const auto versionFor = [&f] (const juce::String& asked)
    {
        return f.request ("POST", Fixture::rpc ("initialize", object ({ { "protocolVersion", asked } })))
            .json["result"]["protocolVersion"]
            .toString();
    };
    CHECK (versionFor ("2025-06-18") == "2025-06-18");
    CHECK (versionFor ("1999-01-01") == AgentInterface::supportedProtocolVersions()[0]);
    CHECK (versionFor ("") == AgentInterface::supportedProtocolVersions()[0]);

    // A body in chunks, put together only when the last chunk has come.
    const juce::String chunked = "4\r\n{\"a\"\r\n5;x=1\r\n: 12}\r\n0\r\n\r\n";
    juce::MemoryBlock body;
    bool malformed = false;
    CHECK (AgentInterface::decodeChunked (juce::MemoryBlock (chunked.toRawUTF8(), chunked.getNumBytesAsUTF8()), body,
                                          malformed));
    CHECK (body.toString() == "{\"a\": 12}");
    const auto part = chunked.substring (0, 12);
    CHECK_FALSE (AgentInterface::decodeChunked (juce::MemoryBlock (part.toRawUTF8(), part.getNumBytesAsUTF8()), body,
                                                malformed));
    CHECK_FALSE (malformed);
    const juce::String bad = "zz\r\nabc\r\n";
    CHECK_FALSE (
        AgentInterface::decodeChunked (juce::MemoryBlock (bad.toRawUTF8(), bad.getNumBytesAsUTF8()), body, malformed));
    CHECK (malformed);

    // The token: 32 hex digits, a new one each time, in a file only this user can read.
    const auto token = f.agents->getToken();
    CHECK (token.containsOnly ("0123456789abcdef"));
    f.agents->newToken();
    CHECK (f.agents->getToken() != token);
#if ! JUCE_WINDOWS
    struct stat info {};
    REQUIRE (::stat (f.folder.root.getChildFile ("agent-interface.json").getFullPathName().toRawUTF8(), &info) == 0);
    CHECK (((unsigned)info.st_mode & 0777u) == 0600u);
#endif
}

TEST_CASE ("With AI off the agent is told only of the tools it has, and told when the music tools come", "[ai][agents]")
{
    Fixture f;
    f.music = false;
    f.agents->setEnabled (true);
    const auto started =
        f.request ("POST", Fixture::rpc ("initialize", object ({ { "clientInfo", object ({ { "name", "T" } }) } })));
    const auto instructions = started.json["result"]["instructions"].toString();
    CHECK (instructions.contains ("off because AI is off"));
    CHECK (started.json["result"]["capabilities"]["tools"]["listChanged"] == juce::var (true));
    const auto id = started.session;

    const auto toolNames = [&f, &id]
    {
        juce::StringArray names;
        const auto listed = f.request ("POST", Fixture::rpc ("tools/list"), id).json["result"]["tools"];
        if (auto* tools = listed.getArray())
            for (auto& t : *tools)
                names.add (t["name"].toString());
        return names;
    };
    CHECK_FALSE (toolNames().contains ("fake_tempo"));
    const auto prompt =
        f.request ("POST",
                   Fixture::rpc ("prompts/get", object ({ { "name", "start_song" },
                                                          { "arguments", object ({ { "description", "reggae" } }) } })),
                   id)
            .json["result"]["messages"][0]["content"]["text"]
            .toString();
    CHECK (prompt.contains ("AI is off"));
    const auto misspelled = f.call (id, "song_sumary", none());
    CHECK ((bool)misspelled["isError"]);
    CHECK (said (misspelled).contains ("what_changed"));

    // AI turned on: the next answer tells the client its tool list changed, then answers.
    f.music = true;
    const auto told = f.request ("POST", Fixture::rpc ("ping"), id);
    CHECK (told.contentType == "text/event-stream");
    CHECK (told.body.contains ("notifications/tools/list_changed"));
    CHECK (told.body.contains ("\"result\""));
    CHECK (f.request ("POST", Fixture::rpc ("ping"), id).contentType != "text/event-stream"); // told once
    CHECK (toolNames().contains ("fake_tempo"));
}

TEST_CASE ("The live interface answers a POST without a length with 411, and reads a chunked one", "[ai][agents]")
{
    Fixture f;
    f.listen();
    REQUIRE (f.agents->isListening());
    const auto port = f.agents->getPort();
    const auto token = f.agents->getToken();
    const auto send = [&] (const juce::String& extraHeaders, const juce::String& body)
    {
        juce::String reply;
        std::atomic<bool> done { false };
        std::thread client (
            [&]
            {
                juce::StreamingSocket socket;
                if (socket.connect ("127.0.0.1", port, 5000))
                {
                    const auto request = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer " + token +
                                         "\r\nContent-Type: application/json\r\n" + extraHeaders + "\r\n" + body;
                    socket.write (request.toRawUTF8(), (int)request.getNumBytesAsUTF8());
                    char buffer[4096];
                    while (socket.waitUntilReady (true, 5000) == 1)
                    {
                        const auto n = socket.read (buffer, (int)sizeof (buffer), false);
                        if (n <= 0)
                            break;
                        reply += juce::String::fromUTF8 (buffer, n);
                    }
                }
                done = true;
            });
        for (int i = 0; i < 2000 && ! done; ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        client.join();
        return reply;
    };
    const juce::String body = R"({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})";
    const auto noLength = send ("Connection: close\r\n", "");
    INFO (noLength);
    CHECK (noLength.startsWith ("HTTP/1.1 411"));
    const auto inChunks =
        send ("Transfer-Encoding: chunked\r\n",
              juce::String::toHexString ((int)body.getNumBytesAsUTF8()) + "\r\n" + body + "\r\n0\r\n\r\n");
    INFO (inChunks);
    CHECK (inChunks.startsWith ("HTTP/1.1 200 OK"));
    CHECK (inChunks.contains ("\"serverInfo\""));
}

namespace
{
/** One HTTP request to the live interface, as an agent's MCP client sends it; the status, the session header and
    the body. Any thread. */
struct HttpReply
{
    int status = 0;
    juce::String session;
    juce::var json;
};

HttpReply post (int port, const juce::String& token, const juce::String& sessionId, const juce::var& body)
{
    HttpReply r;
    juce::StreamingSocket socket;
    if (! socket.connect ("127.0.0.1", port, 5000))
        return r;
    const auto text = juce::JSON::toString (body, true);
    auto request = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer " + token +
                   "\r\nAccept: application/json, text/event-stream\r\nConnection: close\r\n" +
                   (sessionId.isNotEmpty() ? "Mcp-Session-Id: " + sessionId + "\r\n" : juce::String()) +
                   "Content-Type: application/json\r\nContent-Length: " + juce::String ((int)text.getNumBytesAsUTF8()) +
                   "\r\n\r\n" + text;
    socket.write (request.toRawUTF8(), (int)request.getNumBytesAsUTF8());
    juce::MemoryBlock got;
    char buffer[8192];
    while (socket.waitUntilReady (true, 20000) == 1)
    {
        const auto n = socket.read (buffer, (int)sizeof (buffer), false);
        if (n <= 0)
            break;
        got.append (buffer, (size_t)n);
        // Done once the body is as long as the header says.
        const auto all = got.toString();
        const auto headerEnd = all.indexOf ("\r\n\r\n");
        if (headerEnd > 0)
        {
            const auto headers = all.substring (0, headerEnd);
            const auto length = headers.fromFirstOccurrenceOf ("Content-Length: ", false, true)
                                    .upToFirstOccurrenceOf ("\r\n", false, false)
                                    .getIntValue();
            if (length > 0 && (int)got.getSize() >= headerEnd + 4 + length)
                break;
        }
    }
    const auto all = got.toString();
    r.status = all.fromFirstOccurrenceOf (" ", false, false).getIntValue();
    r.session =
        all.fromFirstOccurrenceOf ("Mcp-Session-Id: ", false, true).upToFirstOccurrenceOf ("\r\n", false, false).trim();
    auto payload = all.fromFirstOccurrenceOf ("\r\n\r\n", false, false);
    if (payload.startsWith ("event:") || payload.startsWith ("data:"))
        payload = payload.fromFirstOccurrenceOf ("data:", false, false).upToFirstOccurrenceOf ("\n\n", false, false);
    r.json = juce::JSON::parse (payload);
    return r;
}
} // namespace

TEST_CASE ("Two agents connected at once over HTTP: each one's changes land, none is lost", "[ai][agents]")
{
    Fixture f;
    f.listen();
    REQUIRE (f.agents->isListening());
    const auto port = f.agents->getPort();
    const auto token = f.agents->getToken();
    constexpr int changesEach = 5;

    // Two agents, each on its own thread, add channels as fast as they can. A change made after the other
    // agent's is refused once (it is told what the other did), then made when sent again.
    struct Agent
    {
        juce::String name;
        int made = 0, refused = 0, failed = 0;
        juce::StringArray problems;
    };
    std::array<Agent, 2> agents { Agent { "claude-code" }, Agent { "cursor" } };
    std::atomic<int> finished { 0 };
    std::vector<std::thread> threads;
    threads.reserve (agents.size());
    for (auto& agent : agents)
        threads.emplace_back (
            [&, a = &agent]
            {
                const auto hello =
                    post (port, token, {},
                          Fixture::rpc ("initialize", object ({ { "clientInfo", object ({ { "name", a->name } }) } })));
                if (hello.status != 200 || hello.session.isEmpty())
                {
                    a->problems.add ("initialize: " + juce::String (hello.status));
                    ++finished;
                    return;
                }
                for (int i = 1; i <= changesEach && a->failed < 20; ++i)
                {
                    const auto name = a->name + " " + juce::String (i);
                    const auto reply = post (
                        port, token, hello.session,
                        Fixture::rpc (
                            "tools/call",
                            object ({ { "name", "run_commands" },
                                      { "arguments",
                                        stepsOf ({ command ("channel.add", object ({ { "name", name } })) }) } })));
                    const auto result = reply.json["result"];
                    if (reply.status != 200 || ! result.isObject())
                    {
                        a->problems.add (name + ": HTTP " + juce::String (reply.status));
                        ++a->failed;
                        --i;
                    }
                    else if ((bool)result["isError"])
                    {
                        // Refused: said why, plainly; sent again.
                        if (! said (result).contains ("Another agent"))
                            a->problems.add (name + ": " + said (result));
                        ++a->refused;
                        --i;
                    }
                    else
                        ++a->made;
                }
                ++finished;
            });
    for (int i = 0; i < 12000 && finished < 2; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    for (auto& t : threads)
        t.join();

    for (auto& agent : agents)
    {
        INFO (agent.name << ": " << agent.problems.joinIntoString ("; "));
        CHECK (agent.made == changesEach);
        CHECK (agent.problems.isEmpty());
    }
    // Every change is in the song, once.
    juce::StringArray names;
    for (auto& channel : f.session.getProject().channels)
        names.add (channel.name);
    for (auto& agent : agents)
        for (int i = 1; i <= changesEach; ++i)
            CHECK (names.indexOf (agent.name + " " + juce::String (i)) >= 0);
    CHECK (names.size() == 2 * changesEach);
    CHECK (f.agents->getAgentCount() == 2);
    CHECK (f.agents->getAgentChanges() == 2 * changesEach);
}

TEST_CASE ("The music tools are told what a learned instrument's keys do", "[agents][instruments]")
{
    Fixture f;
    juce::String error;
    auto add = commands::CommandRegistry::get().create (
        "channel.add",
        juce::JSON::parse (R"({"name": "Guitar", "instrument": {"kind": "stock", "stockType": "spinus.3x-osc"}})"),
        error);
    REQUIRE (add != nullptr);
    REQUIRE (f.session.getHistory().perform (std::move (add)).wasOk());
    const auto index = f.folder.root.getChildFile ("sounds");
    InstrumentProfiles::Mode mode;
    mode.setKeys (40, 91, { InstrumentProfiles::Job::plays, {}, InstrumentProfiles::Source::user });
    mode.setKeys (12, 12, { InstrumentProfiles::Job::switches, "palm mute", InstrumentProfiles::Source::user });
    InstrumentProfiles profiles (index);
    profiles.set ("stock-spinus.3x-osc", InstrumentProfiles::Profile { { mode }, {} });
    REQUIRE (profiles.save());

    ai::ContextOptions options;
    options.deviceChoices = false;
    options.profilesFolder = index;
    const auto context = ai::projectContext (f.session, options);
    const auto& instrument = f.session.getProject().channels.back().instrument;
    REQUIRE (instrument.has_value());
    const auto device = juce::String ((int)instrument.value().id.value);
    CHECK (context["instrumentKeys"][juce::Identifier (device)]["modes"][0]["switches"][0]["what"].toString() ==
           "palm mute");
    // And 3x Osc in the list of what can be added carries them too.
    bool listed = false;
    for (auto& d : *context["devices"].getArray())
        if (d["device"]["stockType"].toString() == "spinus.3x-osc")
            listed = d["keys"]["modes"].size() == 1;
    CHECK (listed);
}

TEST_CASE ("The music tools are told what a learned effect suits and what its settings do", "[agents][effects]")
{
    Fixture f;
    juce::String error;
    auto add = commands::CommandRegistry::get().create (
        "insert.addEffect",
        juce::JSON::parse (R"({"insert": )" + juce::String ((int)model::masterInsertId.value) +
                           R"(, "device": {"kind": "stock", "stockType": "spinus.filter"}})"),
        error);
    REQUIRE (add != nullptr);
    REQUIRE (f.session.getHistory().perform (std::move (add)).wasOk());
    const auto index = f.folder.root.getChildFile ("sounds");
    EffectProfiles::Profile profile;
    profile.goodFor = "taming harsh highs";
    profile.settings.push_back ({ "cutoff", "Cutoff", "where the highs start to fall", "2 kHz", "12 kHz", true });
    EffectProfiles profiles (index);
    profiles.set ("stock-spinus.filter", profile);
    REQUIRE (profiles.save());

    ai::ContextOptions options;
    options.deviceChoices = false;
    options.profilesFolder = index;
    const auto context = ai::projectContext (f.session, options);
    const auto device = juce::String ((int)f.session.getProject().mixer.master.effects.front().device.id.value);
    CHECK (context["effectGoodFor"][juce::Identifier (device)].toString() == "taming harsh highs");
    juce::var cutoff;
    for (auto& p : *context["deviceParameters"][juce::Identifier (device)].getArray())
        if (p["id"].toString() == "cutoff")
            cutoff = p;
    REQUIRE (cutoff.isObject());
    CHECK (cutoff["what"].toString() == "where the highs start to fall");
    CHECK (cutoff["safeRange"].toString() == "2 kHz to 12 kHz");
    CHECK ((bool)cutoff["matters"]);
    CHECK (cutoff["range"].toString().contains (" to "));
    // And Filter in the list of what can be added says what it suits.
    bool listed = false;
    for (auto& d : *context["devices"].getArray())
        if (d["device"]["stockType"].toString() == "spinus.filter")
            listed = d["goodFor"].toString() == "taming harsh highs";
    CHECK (listed);
}

TEST_CASE ("Agents read analyzed songs: what was measured, the exact notes only when the user allows it",
           "[ai][agents][analysis]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto sessionId = f.connect();

    // Nothing analyzed yet.
    auto result = f.call (sessionId, "list_analyzed_songs", object ({}));
    CHECK_FALSE ((bool)result["isError"]);
    CHECK (result["content"][0]["text"].toString().startsWith ("No songs are analyzed yet"));

    // One song in the library, as the Analyzer keeps it.
    const auto aiFolder = f.folder.root.getChildFile ("ai");
    auto library = AnalysisLibrary::inAiFolder (aiFolder);
    const juce::String digest = "0123456789abcdef0123456789abcdef";
    juce::Array<juce::var> beats, downbeats, notes, hits;
    for (int i = 0; i < 16; ++i)
        beats.add (i * 0.5);
    for (int i = 0; i < 4; ++i)
        downbeats.add (i * 2.0);
    for (int i = 0; i < 10; ++i)
        notes.add (
            object ({ { "start", i * 1.0 }, { "end", i * 1.0 + 0.5 }, { "pitch", 40 + i }, { "velocity", 90 } }));
    hits.add (object ({ { "time", 0.0 }, { "kind", "kick" }, { "velocity", 100 } }));
    REQUIRE (library.set (
        digest, "Reference Song.flac", "rhythm",
        object ({ { "tempo", 120.0 }, { "beatsPerBar", 4 }, { "beats", beats }, { "downbeats", downbeats } })));
    REQUIRE (library.set (digest, "Reference Song.flac", "key", object ({ { "name", "A minor" } })));
    REQUIRE (library.setIn (digest, "Reference Song.flac", "notes", "htdemucs/bass", notes));
    REQUIRE (library.setIn (digest, "Reference Song.flac", "drums", "htdemucs", hits));

    result = f.call (sessionId, "list_analyzed_songs", object ({}));
    auto text = result["content"][0]["text"].toString();
    INFO (text);
    CHECK (text.contains ("Reference Song.flac"));
    CHECK (text.contains ("notes: htdemucs/bass"));
    CHECK_FALSE (text.contains (f.folder.root.getFullPathName())); // names only, no paths

    // What was measured, by a part of its name; no notes by default.
    result = f.call (sessionId, "song_analysis", object ({ { "song", "reference" } }));
    REQUIRE_FALSE ((bool)result["isError"]);
    auto found = juce::JSON::parse (result["content"][0]["text"].toString());
    CHECK (found["name"] == "Reference Song.flac");
    CHECK ((double)found["rhythm"]["tempo"] == Catch::Approx (120.0));
    CHECK ((int)found["rhythm"]["bars"] == 4);
    CHECK (found["key"]["name"] == "A minor");
    CHECK_FALSE ((bool)found["fullData"]);
    CHECK (found["exactNotes"].toString().contains ("Provide full data through MCP"));
    CHECK (! found.hasProperty ("notes"));

    result = f.call (sessionId, "song_analysis", object ({ { "song", "Reference Song" }, { "part", "bass" } }));
    CHECK ((bool)result["isError"]);
    CHECK (result["content"][0]["text"].toString().contains ("Provide full data through MCP"));
    result = f.call (sessionId, "song_analysis", object ({ { "song", "Another" } }));
    CHECK ((bool)result["isError"]);

    // Allowed: one part's notes, a stretch of time, and the drum hits.
    agents::setFullDataAllowed (aiFolder, true);
    result = f.call (sessionId, "song_analysis",
                     object ({ { "song", "Reference Song" }, { "part", "bass" }, { "from", 2.0 }, { "to", 5.0 } }));
    REQUIRE_FALSE ((bool)result["isError"]);
    found = juce::JSON::parse (result["content"][0]["text"].toString());
    CHECK (found["part"] == "htdemucs/bass");
    REQUIRE (found["notes"].getArray() != nullptr);
    CHECK (found["notes"].getArray()->size() == 3); // starting at 2, 3 and 4 s
    CHECK ((int)found["notes"][0]["pitch"] == 42);

    result =
        f.call (sessionId, "song_analysis", object ({ { "song", digest.substring (0, 20) }, { "part", "drums" } }));
    REQUIRE_FALSE ((bool)result["isError"]);
    found = juce::JSON::parse (result["content"][0]["text"].toString());
    CHECK (found["hits"][0]["kind"] == "kick");

    result = f.call (sessionId, "song_analysis", object ({ { "song", "Reference Song" }, { "part", "vocals" } }));
    CHECK ((bool)result["isError"]);
    CHECK (result["content"][0]["text"].toString().contains ("htdemucs/bass"));

    // The setting keeps the Analyzer's other settings.
    agents::setFullDataAllowed (aiFolder, false);
    CHECK_FALSE (agents::fullDataAllowed (aiFolder));
}

TEST_CASE ("Agents sort analyzed songs into the user's folders and list a folder's songs",
           "[ai][agents][analysis][folders]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto sessionId = f.connect();
    auto library = AnalysisLibrary::inAiFolder (f.folder.root.getChildFile ("ai"));
    const juce::String first = "0123456789abcdef0123456789abcdef", second = "fedcba9876543210fedcba9876543210";
    REQUIRE (library.set (first, "Night Drive.flac", "key", object ({ { "name", "A minor" } })));
    REQUIRE (library.set (second, "Sunny Road.wav", "key", object ({ { "name", "C major" } })));

    // No folders yet: every song is in Unsorted.
    auto result = f.call (sessionId, "analysis_folders", object ({}));
    REQUIRE_FALSE ((bool)result["isError"]);
    auto listed = juce::JSON::parse (said (result));
    CHECK ((int)listed["unsorted"] == 2);
    CHECK (listed["folders"].size() == 0);
    auto songs = juce::JSON::parse (said (f.call (sessionId, "list_analyzed_songs", object ({}))));
    REQUIRE (songs.size() == 2);
    CHECK (songs[0]["folder"].toString().isEmpty());

    // Make a folder, move songs by name into one (made when missing), rename, list.
    result = f.call (sessionId, "analysis_folders", object ({ { "action", "create" }, { "folder", "Synthwave" } }));
    REQUIRE_FALSE ((bool)result["isError"]);
    juce::Array<juce::var> names { "night drive" };
    result = f.call (sessionId, "analysis_folders",
                     object ({ { "action", "move" }, { "folder", "Synthwave/Night" }, { "songs", names } }));
    INFO (said (result));
    REQUIRE_FALSE ((bool)result["isError"]);
    CHECK (said (result).contains ("Night Drive.flac"));
    CHECK (library.folderOf (first) == "Synthwave/Night");
    listed = juce::JSON::parse (said (result).fromFirstOccurrenceOf ("\n", false, false));
    CHECK ((int)listed["unsorted"] == 1);
    REQUIRE (listed["folders"].size() == 2);
    CHECK (listed["folders"][0]["folder"] == "Synthwave");
    CHECK ((int)listed["folders"][0]["songs"] == 0);
    CHECK ((int)listed["folders"][0]["withSubfolders"] == 1);

    // A folder's songs, with its folders'; Unsorted's; a folder that is not there.
    songs =
        juce::JSON::parse (said (f.call (sessionId, "list_analyzed_songs", object ({ { "folder", "synthwave" } }))));
    REQUIRE (songs.size() == 1);
    CHECK (songs[0]["name"] == "Night Drive.flac");
    CHECK (songs[0]["folder"] == "Synthwave/Night");
    songs = juce::JSON::parse (said (f.call (sessionId, "list_analyzed_songs", object ({ { "folder", "Unsorted" } }))));
    REQUIRE (songs.size() == 1);
    CHECK (songs[0]["name"] == "Sunny Road.wav");
    CHECK ((bool)f.call (sessionId, "list_analyzed_songs", object ({ { "folder", "Nowhere" } }))["isError"]);
    CHECK (juce::JSON::parse (said (f.call (sessionId, "song_analysis",
                                            object ({ { "song", "Night Drive" } }))))["folder"] == "Synthwave/Night");

    result = f.call (sessionId, "analysis_folders",
                     object ({ { "action", "rename" }, { "folder", "Synthwave/Night" }, { "to", "After Dark" } }));
    REQUIRE_FALSE ((bool)result["isError"]);
    CHECK (library.folderOf (first) == "After Dark");

    // Deleting a folder keeps its songs (they move up); mistakes are refused with why.
    result = f.call (sessionId, "analysis_folders", object ({ { "action", "delete" }, { "folder", "After Dark" } }));
    REQUIRE_FALSE ((bool)result["isError"]);
    CHECK (said (result).contains ("No analysis was deleted"));
    CHECK (library.folderOf (first).isEmpty());
    CHECK (library.list().size() == 2);
    CHECK ((bool)f.call (sessionId, "analysis_folders",
                         object ({ { "action", "delete" }, { "folder", "Nowhere" } }))["isError"]);
    CHECK ((bool)f.call (sessionId, "analysis_folders",
                         object ({ { "action", "create" }, { "folder", "Unsorted" } }))["isError"]);
    names = { "nothing like it" };
    CHECK ((bool)f.call (sessionId, "analysis_folders",
                         object ({ { "action", "move" }, { "folder", "Synthwave" }, { "songs", names } }))["isError"]);
}

TEST_CASE ("Agents tune a vocal: listen to it, read its notes and a melody's, match it to the melody",
           "[ai][agents][tune]")
{
    Fixture f;
    const auto take = f.folder.root.getChildFile ("vocal.wav");
    {
        std::vector<float> silence (96000, 0.0f);
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (take);
        auto writer = wav.createWriterFor (
            stream,
            juce::AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (16));
        REQUIRE (writer != nullptr);
        const float* channels[] = { silence.data() };
        writer->writeFromFloatArrays (channels, 1, (int)silence.size());
    }

    model::Project p;
    model::Channel melodyChannel;
    melodyChannel.id = p.allocateId<model::ChannelId>();
    melodyChannel.name = "Melody";
    p.channels = { melodyChannel };
    model::Lane lane { p.allocateId<model::LaneId>(), "Vocal" };
    p.playlist.lanes = { lane };
    model::Pattern melody;
    melody.id = p.allocateId<model::PatternId>();
    melody.notes[melodyChannel.id] = { { 0, 1920, 57 }, { 1920, 1440, 60 } }; // at 120 BPM: 0..1 s, 1..1.75 s
    p.patterns = { melody };
    model::AudioClip audio;
    audio.file = take.getFullPathName();
    audio.onTempoChange = "time";
    const auto clip = p.allocateId<model::ClipId>();
    p.playlist.clips.push_back ({ clip, lane.id, 0, 7680, false, audio });
    p.playlist.clips.push_back (
        { p.allocateId<model::ClipId>(), lane.id, 0, 7680, false, model::PatternClip { melody.id, 0 } });
    f.session.getHistory().reset (p);

    f.listen();
    const auto id = f.connect();
    auto said = [] (const juce::var& result) { return result["content"][0]["text"].toString(); };
    const auto clipArgs = object ({ { "clip", (int)clip.value } });
    CHECK (said (f.call (id, "vocal_notes", clipArgs)).contains ("listen_to_vocal"));
    auto result = f.call (id, "listen_to_vocal", clipArgs); // AI off
    CHECK ((bool)result["isError"]);
    CHECK (said (result).contains ("AI"));

    f.heard = juce::JSON::parse (R"({"duration": 2.0, "track": {"times": [0, 0.005], "hz": [220, 220]},
                                     "notes": [{"start": 0.0, "end": 1.0, "pitch": 57.3},
                                               {"start": 1.0, "end": 1.9, "pitch": 59.6}]})");
    CHECK (said (f.call (id, "listen_to_vocal", clipArgs)).startsWith ("Listened"));

    auto notes = juce::JSON::parse (said (f.call (
        id, "vocal_notes", object ({ { "clip", (int)clip.value }, { "channel", (int)melodyChannel.id.value } }))));
    REQUIRE (notes["notes"].size() == 2);
    CHECK ((int)notes["notes"][1]["index"] == 1);
    CHECK ((double)notes["notes"][1]["sounds"] == Catch::Approx (59.6));
    REQUIRE (notes["melody"].size() == 2);
    CHECK ((double)notes["melody"][1]["end"] == Catch::Approx (1.75));
    CHECK (! (bool)notes["tuned"]);

    result = f.call (id, "match_vocal_to_melody",
                     object ({ { "clip", (int)clip.value }, { "channel", (int)melodyChannel.id.value } }));
    INFO (said (result));
    CHECK (! (bool)result["isError"]);
    CHECK (said (result).contains ("2 notes on the melody's pitch, 2 of them on its timing"));
    const auto& tuned = std::get<model::AudioClip> (f.session.getProject().findClip (clip)->content).tune;
    REQUIRE (tuned.size() == 2);
    CHECK (tuned[0].pitch + tuned[0].shift == Catch::Approx (57.0f));
    CHECK (tuned[1].pitch + tuned[1].shift == Catch::Approx (60.0f));
    CHECK (tuned[1].outputEnd() == Catch::Approx (1.75));
    CHECK (f.session.getHistory().getUndoDescriptions().joinIntoString ("|").contains ("Match vocal to melody"));

    // A channel that plays nothing there.
    result = f.call (id, "match_vocal_to_melody", object ({ { "clip", (int)clip.value }, { "channel", 999 } }));
    CHECK ((bool)result["isError"]);
}

TEST_CASE ("Agents read what song_summary only names: a pattern's notes, a clip's settings, a device's settings",
           "[ai][agents]")
{
    Fixture f;
    model::Project p;
    model::Channel lead;
    lead.id = p.allocateId<model::ChannelId>();
    lead.name = "Lead";
    lead.pan = -0.5f;
    lead.muted = true;
    p.channels = { lead };
    model::Insert vocals;
    vocals.id = p.allocateId<model::InsertId>();
    vocals.name = "Vocals";
    vocals.notesFrom = lead.id;
    model::Device delay;
    delay.id = p.allocateId<model::DeviceId>();
    delay.stockType = "spinus.delay";
    vocals.effects.push_back ({ delay });
    p.mixer.inserts = { vocals };
    model::Pattern riff;
    riff.id = p.allocateId<model::PatternId>();
    riff.name = "Riff";
    riff.swing = 0.25f;
    riff.notes[lead.id] = { { 0, 480, 64 }, { 480, 480, 67 } };
    riff.automation.push_back (
        { { model::ParameterTarget::Kind::channelPan, lead.id }, { { 0, 0.5f }, { 960, 1.0f } } });
    p.patterns = { riff };
    model::Lane lane { p.allocateId<model::LaneId>(), "Lane" };
    lane.solo = true;
    p.playlist.lanes = { lane };
    model::AudioClip audio;
    audio.file = "take.wav";
    audio.gainDb = -3.0f;
    audio.fadeIn = 240;
    const auto audioClip = p.allocateId<model::ClipId>();
    p.playlist.clips.push_back ({ audioClip, lane.id, 0, 3840, false, audio });
    model::AutomationClip sweep;
    sweep.target = { model::ParameterTarget::Kind::channelVolume, lead.id };
    sweep.points = { { 0, 0.2f }, { 1920, 0.8f, 0.5f } };
    const auto sweepClip = p.allocateId<model::ClipId>();
    p.playlist.clips.push_back ({ sweepClip, lane.id, 3840, 1920, false, sweep });
    const model::LauncherTrack track { p.allocateId<model::LauncherTrackId>(), "Loops" };
    const model::Scene scene { p.allocateId<model::SceneId>(), "Intro" };
    p.launcher.tracks = { track };
    p.launcher.scenes = { scene };
    const auto launched = p.allocateId<model::ClipId>();
    p.launcher.clips.push_back ({ launched, track.id, scene.id, 3840, false, model::PatternClip { riff.id, 0 } });
    f.session.getHistory().reset (p);

    f.agents->setEnabled (true);
    const auto id = f.connect();
    const auto read = [&] (const juce::String& tool, const juce::var& arguments)
    {
        const auto result = f.call (id, tool, arguments);
        INFO (said (result));
        CHECK_FALSE ((bool)result["isError"]);
        return juce::JSON::parse (said (result));
    };

    // What song_summary now shows of the mixer, the lanes, the patterns and the launcher.
    const auto summary = read ("song_summary", {});
    CHECK ((double)summary["channels"][0]["pan"] == Catch::Approx (-0.5));
    CHECK ((bool)summary["channels"][0]["muted"]);
    CHECK ((int)summary["inserts"][1]["notesFrom"] == (int)lead.id.value);
    CHECK ((bool)summary["lanes"][0]["solo"]);
    CHECK ((double)summary["patterns"][0]["swing"] == Catch::Approx (0.25));
    CHECK (summary["launcher"]["scenes"][0]["name"] == "Intro");
    CHECK ((int)summary["launcher"]["clips"][0]["pattern"] == (int)riff.id.value);
    CHECK_FALSE ((bool)summary["launcher"]["clips"][0]["loop"]);

    const auto pattern = read ("read_pattern", object ({ { "pattern", (int)riff.id.value } }));
    REQUIRE (pattern["channels"].size() == 1);
    CHECK (pattern["channels"][0]["name"] == "Lead");
    REQUIRE (pattern["channels"][0]["notes"].size() == 2);
    CHECK ((int)pattern["channels"][0]["notes"][1]["pitch"] == 67);
    CHECK ((int)pattern["channels"][0]["notes"][1]["start"] == 480);
    CHECK (pattern["automation"][0]["target"]["kind"] == "channelPan");
    CHECK ((double)pattern["automation"][0]["points"][1]["value"] == Catch::Approx (1.0));
    CHECK (
        read ("read_pattern", object ({ { "pattern", (int)riff.id.value }, { "channel", 999 } }))["channels"].size() ==
        0);
    CHECK ((bool)f.call (id, "read_pattern", object ({ { "pattern", 999 } }))["isError"]);

    const auto clip = read ("read_clip", object ({ { "clip", (int)audioClip.value } }));
    CHECK (clip["type"] == "audio");
    CHECK ((double)clip["gainDb"] == Catch::Approx (-3.0));
    CHECK ((int)clip["fadeIn"] == 240);
    const auto points = read ("read_clip", object ({ { "clip", (int)sweepClip.value } }));
    CHECK (points["target"]["kind"] == "channelVolume");
    CHECK ((double)points["points"][1]["curve"] == Catch::Approx (0.5));
    const auto inLauncher = read ("read_clip", object ({ { "clip", (int)launched.value } }));
    CHECK ((bool)inLauncher["launcher"]);
    CHECK ((int)inLauncher["scene"] == (int)scene.id.value);
    CHECK_FALSE (inLauncher.hasProperty ("lane"));
    CHECK ((bool)f.call (id, "read_clip", object ({ { "clip", 999 } }))["isError"]);

    const auto settings = read ("device_settings", object ({ { "device", (int)delay.id.value } }));
    CHECK (settings["settings"].size() > 3);
    const auto feedback =
        read ("device_settings", object ({ { "device", (int)delay.id.value }, { "find", "feed" } }))["settings"];
    REQUIRE (feedback.size() == 1);
    CHECK (feedback[0]["id"] == "feedback");
    CHECK (feedback[0]["value"] == "35%");
    CHECK (feedback[0]["range"].toString().endsWith ("95%"));
    CHECK ((bool)f.call (id, "device_settings", object ({ { "device", 999 } }))["isError"]);
}

TEST_CASE ("Agents load a Drum Machine kit and samples, only from the project and the sample folders", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto id = f.connect();
    const auto hit = f.openFolder.getChildFile ("hit.wav");
    {
        REQUIRE (f.openFolder.createDirectory());
        std::vector<float> click (4800, 0.0f);
        click[0] = 1.0f;
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (hit);
        auto writer = wav.createWriterFor (
            stream,
            juce::AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (16));
        REQUIRE (writer != nullptr);
        const float* channels[] = { click.data() };
        writer->writeFromFloatArrays (channels, 1, (int)click.size());
    }
    const auto add = [&] (const juce::String& type)
    {
        REQUIRE_FALSE ((bool)f.call (
            id, "run_commands",
            stepsOf ({ command (
                "channel.add",
                object ({ { "name", type },
                          { "instrument", object ({ { "kind", "stock" }, { "stockType", type } }) } })) }))["isError"]);
        f.session.getEdit().dispatchPendingUpdatesSynchronously();
        const auto device = f.session.getProject().channels.back().instrument.value().id;
        auto* plugin = dynamic_cast<tracktion::ExternalPlugin*> (f.session.getAdapter().getDevicePlugin (device));
        REQUIRE (plugin != nullptr);
        return std::pair { (int)device.value, plugin->getAudioPluginInstance() };
    };
    const auto [drumsId, drumsInstance] = add ("spinus.drum-machine");
    auto* drums = dynamic_cast<dsp::DrumMachineProcessor*> (drumsInstance);
    REQUIRE (drums != nullptr);

    // list_presets names the kits; load_sounds loads one.
    CHECK (said (f.call (id, "list_presets", object ({ { "device", drumsId } }))).contains ("Spinus Synth Kit"));
    auto result = f.call (id, "load_sounds", object ({ { "device", drumsId }, { "kit", "Spinus Synth Kit" } }));
    INFO (said (result));
    CHECK_FALSE ((bool)result["isError"]);
    CHECK (drums->getKitDisplayName() == "Spinus Synth Kit");

    // A file in the project's folder, by its path there, onto pad 2.
    result =
        f.call (id, "load_sounds",
                object ({ { "device", drumsId }, { "files", juce::Array<juce::var> { "hit.wav" } }, { "pad", 2 } }));
    INFO (said (result));
    CHECK_FALSE ((bool)result["isError"]);
    CHECK (drums->getPads()[1].name.containsIgnoreCase ("hit"));

    const auto [samplerId, samplerInstance] = add ("spinus.sampler");
    auto* sampler = dynamic_cast<dsp::SamplerProcessor*> (samplerInstance);
    REQUIRE (sampler != nullptr);
    result =
        f.call (id, "load_sounds",
                object ({ { "device", samplerId }, { "files", juce::Array<juce::var> { hit.getFullPathName() } } }));
    INFO (said (result));
    CHECK_FALSE ((bool)result["isError"]);
    CHECK (sampler->getZones().size() == 1);

    // Refused: a file outside, both or neither of kit and files, a kit on a Sampler, no such kit.
    CHECK ((bool)f.call (
        id, "load_sounds",
        object ({ { "device", samplerId }, { "files", juce::Array<juce::var> { "/etc/hostname" } } }))["isError"]);
    CHECK ((bool)f.call (id, "load_sounds", object ({ { "device", samplerId } }))["isError"]);
    CHECK ((bool)f.call (id, "load_sounds", object ({ { "device", samplerId }, { "kit", "Magpie" } }))["isError"]);
    result = f.call (id, "load_sounds", object ({ { "device", drumsId }, { "kit", "No Such Kit" } }));
    CHECK ((bool)result["isError"]);
    CHECK (said (result).contains ("Spinus Synth Kit"));
}

TEST_CASE ("Agents are told the learned instruments and their banks, and a learned bank is a preset",
           "[ai][agents][instruments]")
{
    Fixture f (false); // works with AI off
    f.agents->setEnabled (true);
    const auto id = f.connect();
    const auto answer = [&] (const juce::String& tool, const juce::var& arguments)
    {
        const auto result = f.call (id, tool, arguments);
        INFO (result["content"][0]["text"].toString());
        REQUIRE_FALSE ((bool)result["isError"]);
        return juce::JSON::parse (result["content"][0]["text"].toString());
    };
    const auto indexFolder = f.folder.root.getChildFile ("ai/sounds");
    f.session.getSoundIndex().setFolder (indexFolder);
    CHECK (answer ("learned_instruments", object ({})).size() == 0); // nothing learned yet

    // Two of Spinus's own instruments stand in: one learned as it is, one as a sample player with two banks.
    std::vector<plugins::DeviceList::Entry> instruments;
    for (auto& entry : f.session.getDeviceList().getEntries())
        if (entry.instrument && entry.available && entry.device.stockType.isNotEmpty())
            instruments.push_back (entry);
    REQUIRE (instruments.size() >= 2);
    const auto synth = InstrumentPresets::libraryOf (instruments[0].device);
    const auto player = InstrumentPresets::libraryOf (instruments[1].device);
    REQUIRE (synth != player);

    InstrumentProfiles profiles (indexFolder);
    InstrumentProfiles::Mode mode;
    mode.name = "Strummer";
    mode.goodFor = "strummed rhythm";
    mode.setKeys (40, 88, { InstrumentProfiles::Job::plays, {}, InstrumentProfiles::Source::user });
    mode.setKeys (24, 24,
                  { InstrumentProfiles::Job::switches, "palm mute", InstrumentProfiles::Source::manual,
                    "before the notes; a low velocity mutes more" });
    // A key only heard to change something has no name worth listing in short.
    mode.setKeys (26, 26,
                  { InstrumentProfiles::Job::switches, "changes how it plays", InstrumentProfiles::Source::probing });
    mode.enter = "the Strum Mode toggle";
    mode.enterKey = 97;
    profiles.set (synth, InstrumentProfiles::Profile { { mode }, {} });
    InstrumentProfiles::Profile whole;
    whole.byBank = true;
    profiles.set (player, whole);
    const InstrumentBank bass { "/s/Basses/Growlybass.sfz", "Growlybass" }, old { "/s/Old/Old Kit.sfz", "Old Kit" };
    for (const auto& bank : { bass, old })
    {
        InstrumentProfiles::Mode keys;
        keys.setKeys (28, 60, { InstrumentProfiles::Job::plays, {}, InstrumentProfiles::Source::probing });
        InstrumentProfiles::Profile own { { keys }, {} };
        own.bankName = bank.name;
        profiles.set (InstrumentProfiles::keyForBank (player, bank), own);
    }
    REQUIRE (profiles.save());
    // Only the bass's sound was kept when it was learned.
    const auto state = f.folder.root.getChildFile ("bass.state");
    REQUIRE (state.replaceWithText ("the plugin's state naming /s/Basses/Growlybass.sfz"));
    REQUIRE (profiles.keepBankSound (InstrumentProfiles::keyForBank (player, bass), state));

    const auto learned = answer ("learned_instruments", object ({}));
    REQUIRE (learned.size() == 2);
    const auto find = [&] (const juce::String& name) -> juce::var
    {
        for (int i = 0; i < learned.size(); ++i)
            if (learned[i]["instrument"].toString() == name)
                return learned[i];
        return {};
    };
    const auto plain = find (instruments[0].name);
    REQUIRE (plain.isObject());
    CHECK (plain["device"]["stockType"].toString() == instruments[0].device.stockType);
    CHECK (plain["modes"][0]["name"].toString() == "Strummer");
    CHECK (plain["modes"][0]["goodFor"].toString() == "strummed rhythm");
    CHECK (plain["modes"][0]["plays"].toString().isNotEmpty());
    CHECK (plain["modes"][0]["enter"].toString() == "the Strum Mode toggle");
    CHECK (plain["modes"][0]["enterKey"].toString() == "C#8");
    CHECK (plain["modes"][0]["switches"].toString() == "palm mute (C2)"); // the named ones, with their keys
    CHECK (! plain.hasProperty ("keys"));                                 // in full only when asked
    const auto banks = find (instruments[1].name)["banks"];
    REQUIRE (banks.size() == 2);
    CHECK (banks[0]["bank"].toString() == "Growlybass"); // the one that loads by name first
    CHECK (banks[0]["preset"].toString() == "Learned banks/Growlybass");
    CHECK (banks[0]["plays"].toString().isNotEmpty());
    CHECK (banks[1]["bank"].toString() == "Old Kit");
    CHECK (! banks[1].hasProperty ("preset"));
    CHECK (banks[1]["note"].toString().contains ("can't be loaded by name"));

    // Narrowed by words (an instrument's or a bank's name), with the keys in full.
    const auto narrowed = answer ("learned_instruments", object ({ { "find", "growly" }, { "keys", true } }));
    REQUIRE (narrowed.size() == 1);
    REQUIRE (narrowed[0]["banks"].size() == 1);
    CHECK (narrowed[0]["banks"][0]["keys"]["bank"].toString() == "Growlybass");
    const auto full = answer ("learned_instruments", object ({ { "find", instruments[0].name }, { "keys", true } }));
    REQUIRE (full.size() == 1);
    CHECK (full[0]["keys"]["modes"][0]["switches"][0]["what"].toString() == "palm mute");
    CHECK (full[0]["keys"]["modes"][0]["switches"][0]["how"].toString() ==
           "before the notes; a low velocity mutes more"); // and survived the profile's file

    // The summary an agent starts with names them: the banks that load by name only.
    const auto summary = answer ("song_summary", object ({}))["learnedInstruments"];
    REQUIRE (summary.size() == 2);
    bool told = false;
    for (int i = 0; i < summary.size(); ++i)
        if (summary[i]["instrument"].toString() == instruments[1].name)
        {
            told = true;
            REQUIRE (summary[i]["banks"].size() == 1);
            CHECK (summary[i]["banks"][0].toString() == "Growlybass");
        }
    CHECK (told);
    // And the music tools' context too.
    ai::ContextOptions options;
    options.profilesFolder = indexFolder;
    CHECK (ai::projectContext (f.session, options)["learnedInstruments"].size() == 2);

    // The bank is among the player's presets, as its kept state: device.loadPreset loads it by that name.
    juce::String problem;
    const auto presets = pluginPresets::find (f.session, instruments[1].device, problem);
    const auto* bank = pluginPresets::match (presets, "Learned banks/Growlybass");
    REQUIRE (bank != nullptr);
    CHECK (bank->kind == InstrumentPreset::Kind::state);
    CHECK (bank->state.toString() == "the plugin's state naming /s/Basses/Growlybass.sfz");
    CHECK (pluginPresets::match (presets, "Old Kit") == nullptr);
}

TEST_CASE ("Agents teach an instrument: how to play it, its modes and keys, exported and imported",
           "[ai][agents][instruments]")
{
    using Job = InstrumentProfiles::Job;
    using Source = InstrumentProfiles::Source;
    Fixture f (false); // works with AI off
    f.agents->setEnabled (true);
    const auto id = f.connect();
    const auto answer = [&] (const juce::String& tool, const juce::var& arguments)
    {
        const auto result = f.call (id, tool, arguments);
        INFO (result["content"][0]["text"].toString());
        REQUIRE_FALSE ((bool)result["isError"]);
        return juce::JSON::parse (result["content"][0]["text"].toString());
    };
    const auto refused = [&] (const juce::String& tool, const juce::var& arguments)
    {
        const auto result = f.call (id, tool, arguments);
        INFO (said (result));
        REQUIRE ((bool)result["isError"]);
        return said (result);
    };
    const auto indexFolder = f.folder.root.getChildFile ("ai/sounds");
    f.session.getSoundIndex().setFolder (indexFolder);
    for (auto* tool : { "teach_instrument", "export_instrument_profile", "import_instrument_profile" })
    {
        bool listed = false;
        const auto tools = f.request ("POST", Fixture::rpc ("tools/list"), id).json["result"]["tools"];
        for (int i = 0; i < tools.size(); ++i)
            listed = listed || tools[i]["name"].toString() == tool;
        CHECK (listed);
    }

    // Two channels with two of Spinus's own instruments, and a third whose bank decides its keys.
    std::vector<plugins::DeviceList::Entry> instruments;
    for (auto& entry : f.session.getDeviceList().getEntries())
        if (entry.instrument && entry.available && entry.device.stockType.isNotEmpty())
            instruments.push_back (entry);
    REQUIRE (instruments.size() >= 3);
    const auto add = [&] (const plugins::DeviceList::Entry& entry, const juce::String& name)
    {
        const auto made = f.call (
            id, "run_commands",
            stepsOf ({ command (
                "channel.add", object ({ { "name", name },
                                         { "instrument", object ({ { "kind", "stock" },
                                                                   { "stockType", entry.device.stockType } }) } })) }));
        INFO (said (made));
        REQUIRE_FALSE ((bool)made["isError"]);
        REQUIRE (f.session.getProject().channels.back().instrument.has_value());
        return (int)f.session.getProject().channels.back().instrument->id.value;
    };
    const auto guitar = add (instruments[0], "Guitar");
    const auto other = add (instruments[1], "Other");
    const auto guitarKey = InstrumentPresets::libraryOf (instruments[0].device);
    const auto otherKey = InstrumentPresets::libraryOf (instruments[1].device);
    const auto undoSteps = f.session.getHistory().getUndoDescriptions().strings.size();
    const auto read = [&] (const juce::String& key)
    {
        InstrumentProfiles profiles (indexFolder);
        profiles.load();
        REQUIRE (profiles.hasOwn (key));
        return profiles.get (key).value();
    };

    // What is wrong is refused, in words, and nothing is kept.
    CHECK (
        refused ("teach_instrument", object ({ { "device", 999 }, { "howToPlay", "x" } })).contains ("no device 999"));
    CHECK (refused ("teach_instrument", object ({ { "device", guitar } })).contains ("give 'howToPlay'"));
    CHECK (refused ("teach_instrument", object ({ { "device", guitar }, { "howToPlay", 3 } })).contains ("is text"));
    const auto modesOf = [] (std::initializer_list<juce::var> modes)
    {
        juce::Array<juce::var> list;
        for (auto& m : modes)
            list.add (m);
        return juce::var (list);
    };
    const auto keysOf = modesOf; // a list either way
    CHECK (refused ("teach_instrument",
                    object ({ { "device", guitar }, { "modes", modesOf ({ object ({ { "goodFor", "x" } }) }) } }))
               .contains ("give the mode's 'name'"));
    CHECK (
        refused ("teach_instrument",
                 object ({ { "device", guitar },
                           { "howToPlay", "fine" },
                           { "modes",
                             modesOf ({ object (
                                 { { "name", "Strummer" },
                                   { "keys", keysOf ({ object ({ { "from", 24 }, { "job", "sings" } }) }) } }) }) } }))
            .contains ("'job' is one of"));
    CHECK (
        refused ("teach_instrument",
                 object ({ { "device", guitar },
                           { "modes",
                             modesOf ({ object (
                                 { { "name", "Strummer" },
                                   { "keys", keysOf ({ object ({ { "from", 200 }, { "job", "plays" } }) }) } }) }) } }))
            .contains ("'from' is a whole number from 0 to 127"));
    CHECK (refused ("teach_instrument",
                    object ({ { "device", guitar },
                              { "modes", modesOf ({ object ({ { "name", "Strummer" }, { "voices", "many" } }) }) } }))
               .contains ("'voices' is"));
    {
        InstrumentProfiles profiles (indexFolder);
        profiles.load();
        CHECK_FALSE (profiles.hasOwn (guitarKey));
    }
    CHECK (refused ("export_instrument_profile", object ({ { "device", other }, { "file", "other.json" } }))
               .contains ("knows nothing of"));

    // Notes alone: kept, and told to agents.
    auto taught = answer (
        "teach_instrument",
        object ({ { "device", guitar },
                  { "howToPlay", "The pitch wheel bends up to two semitones.\nThe mod wheel adds vibrato." } }));
    CHECK ((bool)taught["ok"]);
    CHECK (taught["changed"].size() == 1);
    CHECK (taught["keys"]["howToPlay"].toString().contains ("\nThe mod wheel adds vibrato."));
    CHECK (read (guitarKey).howToPlay.startsWith ("The pitch wheel bends"));
    REQUIRE (read (guitarKey).modes.size() == 1);
    auto learned = answer ("learned_instruments", object ({}));
    REQUIRE (learned.size() == 1);
    CHECK (learned[0]["howToPlay"].toString().contains ("'keys': true")); // in short: that there are notes
    learned = answer ("learned_instruments", object ({ { "keys", true } }));
    CHECK (learned[0]["keys"]["howToPlay"].toString().startsWith ("The pitch wheel bends"));
    // The channel's keys in song_summary carry them too.
    bool inSummary = false;
    const auto channels = answer ("song_summary", object ({}))["channels"];
    for (int i = 0; i < channels.size(); ++i)
        inSummary = inSummary || channels[i]["keys"]["howToPlay"].toString().startsWith ("The pitch wheel bends");
    CHECK (inSummary);

    // A mode added, with its keys.
    taught = answer (
        "teach_instrument",
        object (
            { { "device", guitar },
              { "modes",
                modesOf ({ object (
                    { { "name", "Strummer" },
                      { "enter", "the strummer switch in the plugin's window" },
                      { "enterKey", 97 },
                      { "goodFor", "strummed rhythm" },
                      { "voices", "chords" },
                      { "howToPlay", "Hold a chord, then press a strum key for each stroke." },
                      { "keys",
                        keysOf (
                            { object ({ { "from", 36 }, { "to", 59 }, { "job", "special" }, { "what", "chord keys" } }),
                              object ({ { "from", 24 },
                                        { "job", "switches" },
                                        { "what", "palm mute" },
                                        { "how", "hold it while the notes play" } }),
                              object ({ { "from", 60 },
                                        { "to", 61 },
                                        { "job", "special" },
                                        { "what", "strum down" } }) }) } }) }) } }));
    CHECK ((int)taught["keysSet"] == 27);
    CHECK ((int)taught["keysLeftAlone"] == 0);
    CHECK (taught["changed"][0].toString().startsWith ("mode Strummer added"));
    CHECK (taught["keys"]["modes"][1]["howToPlay"].toString() ==
           "Hold a chord, then press a strum key for each stroke.");
    auto profile = read (guitarKey);
    REQUIRE (profile.modes.size() == 2);
    CHECK (profile.howToPlay.startsWith ("The pitch wheel bends")); // left out: stays
    CHECK (profile.modes[1].name == "Strummer");
    CHECK (profile.modes[1].enterKey == 97);
    CHECK (profile.modes[1].voices == InstrumentProfiles::Voices::chords);
    CHECK (profile.modes[1].keys[24].job == Job::switches);
    CHECK (profile.modes[1].keys[24].what == "palm mute");
    CHECK (profile.modes[1].keys[24].how == "hold it while the notes play");
    CHECK (profile.modes[1].keys[24].source == Source::agent);
    CHECK (profile.modes[1].keys[59].source == Source::agent);
    CHECK (profile.modes[1].keys[62].job == Job::unknown);

    // The user sets two keys themselves; an agent's later word doesn't change them.
    {
        InstrumentProfiles profiles (indexFolder);
        profiles.load();
        auto mine = profiles.get (guitarKey).value();
        mine.modes[1].setKeys (60, 61, { Job::special, "my own strum", Source::user });
        profiles.set (guitarKey, mine);
        REQUIRE (profiles.save());
    }
    // Merged into the mode by its name, whatever the case: what is given replaces, the rest stays.
    taught = answer (
        "teach_instrument",
        object ({ { "device", guitar },
                  { "modes",
                    modesOf ({ object (
                        { { "name", "strummer" },
                          { "goodFor", "strummed rhythm, folk and country" },
                          { "keys",
                            keysOf ({ object ({ { "from", 60 }, { "to", 62 }, { "job", "unused" } }) }) } }) }) } }));
    CHECK ((int)taught["keysSet"] == 1);
    CHECK ((int)taught["keysLeftAlone"] == 2);
    CHECK (taught["note"].toString().startsWith ("2 keys the user set were left"));
    profile = read (guitarKey);
    REQUIRE (profile.modes.size() == 2);
    CHECK (profile.modes[1].name == "Strummer");
    CHECK (profile.modes[1].goodFor == "strummed rhythm, folk and country");
    CHECK (profile.modes[1].enter == "the strummer switch in the plugin's window");
    CHECK (profile.modes[1].enterKey == 97);
    CHECK (profile.modes[1].howToPlay.startsWith ("Hold a chord"));
    CHECK (profile.modes[1].keys[60].what == "my own strum");
    CHECK (profile.modes[1].keys[60].source == Source::user);
    CHECK (profile.modes[1].keys[62].job == Job::unused);
    CHECK (profile.modes[1].keys[62].source == Source::agent);
    CHECK (profile.modes[1].keys[36].what == "chord keys");
    // The same again changes nothing; an empty text removes notes.
    taught = answer ("teach_instrument",
                     object ({ { "device", guitar },
                               { "modes", modesOf ({ object ({ { "name", "Strummer" }, { "enterKey", 97 } }) }) } }));
    CHECK (taught["changed"].size() == 0);
    taught = answer ("teach_instrument",
                     object ({ { "device", guitar },
                               { "modes", modesOf ({ object ({ { "name", "Strummer" }, { "howToPlay", "" } }) }) } }));
    CHECK (read (guitarKey).modes[1].howToPlay.isEmpty());
    CHECK (read (guitarKey).howToPlay.isNotEmpty());

    // Exported to a file in the project's folder, as the window's Export... writes it.
    CHECK (refused ("export_instrument_profile", object ({ { "device", guitar }, { "file", "/etc/guitar.json" } }))
               .contains ("outside the project"));
    CHECK (refused ("export_instrument_profile", object ({ { "device", guitar }, { "file", "../guitar.json" } }))
               .contains ("climbs out"));
    CHECK (refused ("export_instrument_profile", object ({ { "device", guitar } })).contains ("give 'file'"));
    const auto exported =
        answer ("export_instrument_profile", object ({ { "device", guitar }, { "file", "profiles/guitar" } }));
    const auto file = f.openFolder.getChildFile ("profiles/guitar.json");
    CHECK (exported["file"].toString() == file.getFullPathName());
    REQUIRE (file.existsAsFile());
    const auto shared = juce::JSON::parse (file);
    CHECK (shared["kind"].toString() == "spinus.instrument-profile");
    CHECK (shared["instrument"].toString() == instruments[0].name);
    CHECK (shared["profile"]["howToPlay"].toString().startsWith ("The pitch wheel bends"));

    // Imported into another instrument, where the user set a key already: theirs stays.
    {
        InstrumentProfiles profiles (indexFolder);
        profiles.load();
        InstrumentProfiles::Mode strummer;
        strummer.name = "Strummer";
        strummer.setKeys (24, 24, { Job::switches, "mute, as I call it", Source::user });
        InstrumentProfiles::Mode normal;
        profiles.set (otherKey, InstrumentProfiles::Profile { { normal, strummer }, {} });
        REQUIRE (profiles.save());
    }
    CHECK (refused ("import_instrument_profile", object ({ { "device", other }, { "file", "profiles/none.json" } }))
               .contains ("there is no file"));
    REQUIRE (f.openFolder.getChildFile ("notes.json").replaceWithText ("{\"kind\": \"notes\"}"));
    CHECK (refused ("import_instrument_profile", object ({ { "device", other }, { "file", "notes.json" } }))
               .contains ("it is not an instrument profile Spinus exported"));
    const auto imported =
        answer ("import_instrument_profile", object ({ { "device", other }, { "file", "profiles/guitar.json" } }));
    CHECK ((int)imported["changed"] > 0);
    CHECK (imported["exportedFor"].toString() == instruments[0].name);
    CHECK (imported["keys"]["howToPlay"].toString().startsWith ("The pitch wheel bends"));
    profile = read (otherKey);
    REQUIRE (profile.modes.size() == 2);
    CHECK (profile.howToPlay.startsWith ("The pitch wheel bends"));
    CHECK (profile.modes[1].enterKey == 97);
    CHECK (profile.modes[1].keys[24].what == "mute, as I call it");
    CHECK (profile.modes[1].keys[24].source == Source::user);
    CHECK (profile.modes[1].keys[36].what == "chord keys");
    CHECK (profile.modes[1].keys[36].source == Source::imported);
    CHECK (profile.modes[1].keys[60].what == "my own strum"); // the exporter's own marks come as imported
    CHECK (profile.modes[1].keys[60].source == Source::imported);

    // An instrument whose bank decides its keys: the notes go to the bank its channel plays.
    const auto playerKey = InstrumentPresets::libraryOf (instruments[2].device);
    {
        InstrumentProfiles profiles (indexFolder);
        profiles.load();
        InstrumentProfiles::Profile whole;
        whole.byBank = true;
        profiles.set (playerKey, whole);
        REQUIRE (profiles.save());
    }
    const auto player = add (instruments[2], "Player");
    const auto channelId = (int)f.session.getProject().channels.back().id.value;
    REQUIRE_FALSE ((bool)f.call (
        id, "run_commands",
        stepsOf (
            { command ("channel.set", object ({ { "channel", channelId }, { "bank", "Growlybass" } })) }))["isError"]);
    taught =
        answer ("teach_instrument", object ({ { "device", player }, { "howToPlay", "Slides sound best below C3." } }));
    CHECK (taught["bank"].toString() == "Growlybass");
    {
        InstrumentProfiles profiles (indexFolder);
        profiles.load();
        const auto banks = profiles.banksOf (playerKey);
        REQUIRE (banks.size() == 1);
        CHECK (banks[0].name == "Growlybass");
        const auto own = profiles.get (playerKey, banks[0]);
        REQUIRE (own.has_value());
        CHECK (own.value().howToPlay == "Slides sound best below C3.");
        CHECK (own.value().bankName == "Growlybass");
        CHECK (profiles.byBank (playerKey));
    }

    // None of it changed the song: only the channels added and the bank named are undo steps.
    CHECK (f.session.getHistory().getUndoDescriptions().strings.size() == undoSteps + 2);
}

TEST_CASE ("Agents find sounds in the sound index and read an audio file's length, tempo and key", "[ai][agents]")
{
    Fixture f (false); // both work with AI off
    f.agents->setEnabled (true);
    const auto id = f.connect();
    const auto answer = [&] (const juce::String& tool, const juce::var& arguments)
    {
        const auto result = f.call (id, tool, arguments);
        INFO (result["content"][0]["text"].toString());
        REQUIRE_FALSE ((bool)result["isError"]);
        return juce::JSON::parse (result["content"][0]["text"].toString());
    };

    // An index with two Surge XT presets and a kick sample.
    const auto indexFolder = f.folder.root.getChildFile ("ai/sounds");
    f.session.getSoundIndex().setFolder (indexFolder);
    CHECK (
        f.call (id, "find_sounds", object ({})).getProperty ("content", {})[0]["text"].toString().contains ("empty"));
    {
        SoundIndex index (indexFolder);
        SoundIndex::Instrument surge;
        surge.source.key = "surge-xt";
        surge.source.name = "Surge XT";
        surge.source.format = "CLAP";
        surge.source.stockType = "bundled.surge-xt";
        surge.complete = true;
        for (auto [name, category, role] :
             { std::tuple { "Warm Pad", "Pads", "pad" }, std::tuple { "Reese", "Basses", "bass" } })
            surge.sounds.add (
                object ({ { "id", name }, { "name", name }, { "category", category }, { "role", role } }));
        index.instruments[surge.source.key] = surge;
        index.samples.push_back ({ "/samples/Kicks/Deep Kick.wav", 1, 1,
                                   object ({ { "kind", "one-shot" }, { "class", "kick" }, { "duration", 0.4 } }) });
        REQUIRE (index.saveInstrument (surge));
        REQUIRE (index.saveSamples());
        REQUIRE (index.saveIndex());
    }
    const auto pads = answer ("find_sounds", object ({ { "find", "warm" } }))["sounds"];
    REQUIRE (pads.size() == 1);
    CHECK (pads[0]["name"].toString() == "Warm Pad");
    CHECK (pads[0]["instrument"].toString() == "Surge XT");
    CHECK (pads[0]["device"]["stockType"].toString() == "bundled.surge-xt"); // what channel.add takes
    const auto basses = answer ("find_sounds", object ({ { "role", "bass" } }))["sounds"];
    REQUIRE (basses.size() == 1);
    CHECK (basses[0]["name"].toString() == "Reese");
    const auto kicks = answer ("find_sounds", object ({ { "kind", "sample" } }))["sounds"];
    REQUIRE (kicks.size() == 1);
    CHECK (kicks[0]["class"].toString() == "kick");
    CHECK (kicks[0]["file"].toString().endsWith ("Deep Kick.wav"));
    const auto few = answer ("find_sounds", object ({ { "limit", 1 } }));
    CHECK (few["sounds"].size() == 1);
    CHECK (few["more"].toString().contains ("of 3"));

    // A two-second loop in the project's folder, named with its tempo.
    f.openFolder.createDirectory();
    const auto loop = f.openFolder.getChildFile ("audio/Beat 120bpm.wav");
    loop.getParentDirectory().createDirectory();
    {
        const double rate = 44100;
        juce::AudioBuffer<float> audio (1, (int)(2 * rate));
        audio.clear();
        for (int beat = 0; beat < 4; ++beat) // a click every half second
            for (int i = 0; i < 2000; ++i)
                audio.setSample (0, beat * (int)(rate / 2) + i,
                                 0.5f * std::sin ((float)i * 0.3f) * (1.0f - (float)i / 2000.0f));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (loop);
        auto writer = wav.createWriterFor (
            stream, juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (1).withBitsPerSample (16));
        REQUIRE (writer != nullptr);
        writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
    }
    REQUIRE (f.call (id, "run_commands",
                     object ({ { "steps", juce::Array<juce::var> { object (
                                              { { "command", "project.setTempo" },
                                                { "parameters", object ({ { "bpm", 90 } }) } }) } } }))
                 .getProperty ("isError", false) == juce::var (false));
    const auto info = answer ("audio_file_info", object ({ { "file", "audio/Beat 120bpm.wav" } }));
    CHECK ((double)info["seconds"] == Catch::Approx (2.0));
    CHECK ((int)info["ticksAtSongTempo"] == 2880); // 2 s at 90 BPM: 3 beats
    CHECK ((int)info["channels"] == 1);
    CHECK ((double)info["tempo"] == Catch::Approx (120.0));
    CHECK (info["tempoFrom"].toString() == "name");

    // The background import returns a path ready for either clip command, without placing anything.
    const auto source = f.openFolder.getChildFile ("Verse.wav");
    REQUIRE (loop.copyFileTo (source));
    CHECK ((bool)f.call (id, "import_audio", object ({ { "file", "Verse.wav" } }))["isError"]);
    f.session.setProjectFolder (f.openFolder);
    const auto imported = answer ("import_audio", object ({ { "file", "Verse.wav" } }));
    CHECK (imported["file"].toString() == "Verse.wav");
    CHECK ((int)imported["ticksAtSongTempo"] == 2880);
    CHECK (source.hasIdenticalContentTo (f.openFolder.getChildFile ("audio/Verse.wav")));
    CHECK (f.session.getProject().playlist.clips.empty());
    CHECK ((bool)f.call (id, "import_audio", object ({ { "file", "../outside.wav" } }))["isError"]);
    CHECK ((bool)f.call (id, "import_audio", object ({ { "file", "missing.wav" } }))["isError"]);

    // Only where agents may look.
    const auto outside = f.call (id, "audio_file_info", object ({ { "file", "/etc/passwd" } }));
    CHECK ((bool)outside["isError"]);
    CHECK (outside["content"][0]["text"].toString().contains ("outside the project"));
    CHECK ((bool)f.call (id, "audio_file_info", object ({ { "file", "audio/missing.wav" } }))["isError"]);
}

TEST_CASE ("song_stems lists an analyzed song's kept stems and copies them into the project, without the song's file",
           "[ai][agents][analysis]")
{
    Fixture f (false); // works with AI off
    f.agents->setEnabled (true);
    const auto id = f.connect();
    auto library = AnalysisLibrary::inAiFolder (f.folder.root.getChildFile ("ai"));
    const juce::String digest = "0123456789abcdef0123456789abcdef";
    REQUIRE (library.set (digest, "Reference Song.flac", "rhythm",
                          object ({ { "tempo", 120.0 }, { "firstDownbeat", 0.1 }, { "beatsPerBar", 4 } })));
    const auto tone = [&f] (const juce::String& name)
    {
        const auto file = f.folder.root.getChildFile ("made").getChildFile (name + ".wav");
        file.getParentDirectory().createDirectory();
        file.deleteFile();
        std::vector<float> samples (44100, 0.0f);
        for (size_t i = 0; i < samples.size(); ++i)
            samples[i] = 0.2f * std::sin ((float)i * 0.05f);
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        auto writer = juce::WavAudioFormat().createWriterFor (
            stream,
            juce::AudioFormatWriterOptions().withSampleRate (44100.0).withNumChannels (1).withBitsPerSample (16));
        const float* channels[] = { samples.data() };
        writer->writeFromFloatArrays (channels, 1, (int)samples.size());
        return file;
    };
    const auto never = [] { return false; };

    // Nothing kept of it (never split, or its stems deleted): said, and nothing to copy.
    auto result = f.call (id, "song_stems", object ({ { "song", "reference" } }));
    REQUIRE_FALSE ((bool)result["isError"]);
    CHECK (juce::JSON::parse (said (result))["separations"].size() == 0);
    result = f.call (id, "song_stems", object ({ { "song", "reference" }, { "copy", true } }));
    CHECK ((bool)result["isError"]);
    CHECK (said (result).contains ("No stems are kept"));
    CHECK ((bool)f.call (id, "song_stems", object ({ { "song", "Another" } }))["isError"]);

    // Its stems, by separation, with the beat to line them up; names only, no paths.
    REQUIRE (library.keepStems (digest, "htdemucs", { { "bass", tone ("bass") }, { "drums", tone ("drums") } }, never)
                 .wasOk());
    result = f.call (id, "song_stems", object ({ { "song", "reference" } }));
    INFO (said (result));
    REQUIRE_FALSE ((bool)result["isError"]);
    auto kept = juce::JSON::parse (said (result));
    CHECK (kept["name"] == "Reference Song.flac");
    CHECK ((double)kept["firstDownbeat"] == Catch::Approx (0.1));
    REQUIRE (kept["separations"].size() == 1);
    CHECK (kept["separations"][0]["separation"] == "htdemucs");
    CHECK (kept["separations"][0]["stems"].size() == 2);
    CHECK_FALSE (said (result).contains (f.folder.root.getFullPathName()));

    // Copying needs a saved project.
    f.openFolder = juce::File();
    result = f.call (id, "song_stems", object ({ { "song", "reference" }, { "copy", true } }));
    CHECK ((bool)result["isError"]);
    CHECK (said (result).contains ("isn't saved"));
    f.openFolder = f.folder.root.getChildFile ("Song");
    f.openFolder.createDirectory();

    // Copied into the project's audio folder as WAV; each file goes onto a track as it is given.
    result = f.call (id, "song_stems", object ({ { "song", "reference" }, { "copy", true } }));
    INFO (said (result));
    REQUIRE_FALSE ((bool)result["isError"]);
    const auto copied = juce::JSON::parse (said (result));
    CHECK (copied["separation"] == "htdemucs");
    REQUIRE (copied["stems"].size() == 2);
    CHECK (copied["stems"][0]["stem"] == "bass");
    CHECK (copied["stems"][0]["file"] == "bass.wav");
    CHECK (f.openFolder.getChildFile ("audio/bass.wav").existsAsFile());
    CHECK (f.openFolder.getChildFile ("audio/drums.wav").existsAsFile());
    CHECK (f.session.getHistory().getUndoDescriptions().isEmpty()); // copying is no change to the song
    const auto placed = f.call (id, "run_commands",
                                stepsOf ({ command ("lane.add", object ({ { "name", "Bass stem" } }), "lane"),
                                           command ("clip.addAudio", object ({ { "lane", "$lane.lane" },
                                                                               { "file", copied["stems"][0]["file"] },
                                                                               { "start", 0 },
                                                                               { "offset", 192 },
                                                                               { "length", 1920 } })) }));
    INFO (said (placed));
    REQUIRE_FALSE ((bool)placed["isError"]);
    CHECK (f.session.getProject().playlist.clips.size() == 1);

    // Again: the same files, not copies of them.
    result = f.call (id, "song_stems", object ({ { "song", "reference" }, { "copy", true } }));
    REQUIRE_FALSE ((bool)result["isError"]);
    CHECK (juce::JSON::parse (said (result))["stems"][0]["file"] == "bass.wav");

    // Split in two ways: the one to copy is named, as listed or by how many stems it has.
    REQUIRE (library
                 .keepStems (digest, "htdemucs_6s",
                             { { "bass", tone ("bass") }, { "guitar", tone ("guitar") }, { "piano", tone ("piano") } },
                             never)
                 .wasOk());
    result = f.call (id, "song_stems", object ({ { "song", "reference" }, { "copy", true } }));
    CHECK ((bool)result["isError"]);
    CHECK (said (result).contains ("more than one way"));
    CHECK (said (result).contains ("htdemucs_6s (3 stems)"));
    result = f.call (id, "song_stems", object ({ { "song", "reference" }, { "copy", true }, { "separation", "3" } }));
    INFO (said (result));
    REQUIRE_FALSE ((bool)result["isError"]);
    CHECK (juce::JSON::parse (said (result))["separation"] == "htdemucs_6s");
    CHECK (f.openFolder.getChildFile ("audio/guitar.wav").existsAsFile());
    result =
        f.call (id, "song_stems", object ({ { "song", "reference" }, { "copy", true }, { "separation", "HTDEMUCS" } }));
    REQUIRE_FALSE ((bool)result["isError"]);
    CHECK (juce::JSON::parse (said (result))["separation"] == "htdemucs");
    result = f.call (id, "song_stems", object ({ { "song", "reference" }, { "copy", true }, { "separation", "9" } }));
    CHECK ((bool)result["isError"]);
}

TEST_CASE ("analyze_song takes a song in the project or the sample folders, and analysis_progress tells how it goes",
           "[ai][agents][analysis]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto id = f.connect();
    const auto said = [&] (const juce::var& result) { return result["content"][0]["text"].toString(); };

    CHECK (said (f.call (id, "analysis_progress", object ({}))) == "No song was given to analyze_song yet.");

    f.openFolder.getChildFile ("audio").createDirectory();
    const auto song = f.openFolder.getChildFile ("audio/Reference.flac");
    song.replaceWithText ("flac");
    auto result = f.call (id, "analyze_song", object ({ { "file", "audio/Reference.flac" } }));
    CHECK_FALSE ((bool)result["isError"]);
    CHECK (said (result).contains ("\"name\": \"Reference.flac\""));
    CHECK (said (result).contains ("song_analysis"));
    REQUIRE (f.asked.size() == 1);
    CHECK (f.asked[0] == song);
    CHECK (said (f.call (id, "analysis_progress", object ({}))).contains ("Reference.flac"));

    // Only where agents may look, only audio, and only with AI on.
    result = f.call (id, "analyze_song", object ({ { "file", "/etc/passwd" } }));
    CHECK ((bool)result["isError"]);
    CHECK (said (result).contains ("outside the project"));
    f.openFolder.getChildFile ("notes.txt").replaceWithText ("words");
    CHECK ((bool)f.call (id, "analyze_song", object ({ { "file", "notes.txt" } }))["isError"]);
    CHECK ((bool)f.call (id, "analyze_song", object ({ { "file", "audio/Missing.wav" } }))["isError"]);
    f.music = false;
    result = f.call (id, "analyze_song", object ({ { "file", "audio/Reference.flac" } }));
    CHECK ((bool)result["isError"]);
    CHECK (said (result).contains ("AI turned on"));
    CHECK (f.asked.size() == 1);
}

TEST_CASE ("export_audio writes the song to the project's folder, and replaces a file only when asked",
           "[ai][agents][audio]")
{
    Fixture f (false); // works with AI off
    f.agents->setEnabled (true);
    const auto id = f.connect();

    // Not before the project has a folder.
    f.openFolder = juce::File();
    const auto unsaved = f.call (id, "export_audio", none());
    CHECK ((bool)unsaved["isError"]);
    CHECK (said (unsaved).contains ("isn't saved"));
    f.openFolder = f.folder.root.getChildFile ("Song");
    f.openFolder.createDirectory();

    const auto made = f.call (
        id, "run_commands",
        stepsOf (
            { command (
                  "channel.add",
                  object ({ { "name", "Bass" },
                            { "instrument", object ({ { "kind", "stock" }, { "stockType", "spinus.3x-osc" } }) } }),
                  "bass"),
              command ("pattern.add", object ({ { "name", "Loop" }, { "length", 3840 } }), "loop"),
              command (
                  "pattern.setNotes",
                  object ({ { "pattern", "$loop.pattern" },
                            { "channel", "$bass.channel" },
                            { "notes",
                              juce::Array<juce::var> { object (
                                  { { "start", 0 }, { "length", 1920 }, { "pitch", 45 }, { "velocity", 0.8 } }) } } })),
              command ("lane.add", object ({ { "name", "Music" } }), "lane"),
              command ("clip.addPattern",
                       object ({ { "lane", "$lane.lane" }, { "pattern", "$loop.pattern" }, { "start", 0 } })) }));
    INFO (said (made));
    REQUIRE_FALSE ((bool)made["isError"]);

    const auto exported = f.call (id, "export_audio", object ({ { "name", "Mix" }, { "format", "wav16" } }));
    INFO (said (exported));
    REQUIRE_FALSE ((bool)exported["isError"]);
    const auto file = f.openFolder.getChildFile ("Mix.wav");
    CHECK (file.existsAsFile());
    CHECK (juce::JSON::parse (said (exported))["files"][0].toString() == "Mix.wav");
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    {
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        REQUIRE (reader != nullptr);
        CHECK (reader->bitsPerSample == 16);
        CHECK ((double)reader->lengthInSamples / reader->sampleRate > 1.0); // a bar at 120 BPM, and the tail
    }

    // Again: refused unless replacing; a name with folders, a bad format.
    const auto again = f.call (id, "export_audio", object ({ { "name", "Mix" }, { "format", "wav16" } }));
    CHECK ((bool)again["isError"]);
    CHECK (said (again).contains ("already there"));
    CHECK_FALSE ((bool)f.call (id, "export_audio",
                               object ({ { "name", "Mix" }, { "format", "wav16" }, { "replace", true } }))["isError"]);
    CHECK ((bool)f.call (id, "export_audio", object ({ { "name", "../Mix" } }))["isError"]);
    CHECK ((bool)f.call (id, "export_audio", object ({ { "name", "Other" }, { "ending", "fade" } }))["isError"]);

    // As a loop, or cut at the end: exactly as long as the song (a bar at 120 BPM, two seconds).
    for (auto ending : { "loop", "cut" })
    {
        const auto looped = f.call (id, "export_audio", object ({ { "name", ending }, { "ending", ending } }));
        INFO (said (looped));
        REQUIRE_FALSE ((bool)looped["isError"]);
        std::unique_ptr<juce::AudioFormatReader> reader (
            formats.createReaderFor (f.openFolder.getChildFile (juce::String (ending) + ".wav")));
        REQUIRE (reader != nullptr);
        CHECK (reader->lengthInSamples == juce::roundToInt (2.0 * reader->sampleRate));
    }
    CHECK ((bool)f.call (id, "export_audio", object ({ { "format", "ogg" } }))["isError"]);
    CHECK ((bool)f.call (id, "export_audio", object ({ { "pattern", 9999 } }))["isError"]);
}

TEST_CASE ("Agent interface: a checkpoint is played without opening it, and two are compared by their sound",
           "[ai][agents][checkpoints][audio]")
{
    Fixture f (false); // works with AI off
    f.agents->setEnabled (true);
    const auto id = f.connect();
    auto json = [&] (const char* tool, const juce::var& arguments)
    { return juce::JSON::parse (said (f.call (id, tool, arguments))); };
    f.document = std::make_unique<ProjectDocument> (f.session, f.folder.root.getChildFile ("settings"));

    const auto made = f.call (
        id, "run_commands",
        stepsOf (
            { command (
                  "channel.add",
                  object ({ { "name", "Bass" },
                            { "instrument", object ({ { "kind", "stock" }, { "stockType", "spinus.3x-osc" } }) } }),
                  "bass"),
              command ("pattern.add", object ({ { "name", "Loop" }, { "length", 3840 } }), "loop"),
              command (
                  "pattern.setNotes",
                  object ({ { "pattern", "$loop.pattern" },
                            { "channel", "$bass.channel" },
                            { "notes",
                              juce::Array<juce::var> { object (
                                  { { "start", 0 }, { "length", 3600 }, { "pitch", 45 }, { "velocity", 0.8 } }) } } })),
              command ("lane.add", object ({ { "name", "Music" } }), "lane"),
              command ("clip.addPattern",
                       object ({ { "lane", "$lane.lane" }, { "pattern", "$loop.pattern" }, { "start", 0 } })) }));
    INFO (said (made));
    REQUIRE_FALSE ((bool)made["isError"]);
    REQUIRE (f.document->saveAs (f.folder.root.getChildFile ("Heard")).wasOk());
    REQUIRE_FALSE ((bool)f.call (id, "create_checkpoint", object ({ { "name", "Loud" } }))["isError"]);
    REQUIRE_FALSE ((bool)f.call (
        id, "run_commands",
        stepsOf ({ command ("insert.set", object ({ { "insert", 1 }, { "volumeDb", -12.0 } })) }))["isError"]);
    REQUIRE_FALSE ((bool)f.call (id, "create_checkpoint", object ({ { "name", "Quiet" } }))["isError"]);
    CHECK_FALSE ((bool)json ("list_checkpoints", none())["checkpoints"][0]["rendered"]);

    // By their sound: only two checkpoints (each rendered once, and kept), measured as render measures a mix.
    CHECK ((bool)f.call (id, "compare_checkpoints", object ({ { "from", "Loud" }, { "sound", true } }))["isError"]);
    const auto compared =
        json ("compare_checkpoints", object ({ { "from", "Loud" }, { "to", "Quiet" }, { "sound", true } }));
    INFO (juce::JSON::toString (compared));
    REQUIRE (compared["differences"].size() == 1);
    CHECK (compared["differences"][0].toString() == "Mixer: Master: volume 0.0 dB -> -12.0 dB");
    const auto quieter = (double)compared["sound"]["from"]["lufs"] - (double)compared["sound"]["to"]["lufs"];
    CHECK (quieter > 9.0);
    CHECK (quieter < 15.0);
    CHECK (compared["sound"]["heard"][0].toString().contains ("LU quieter"));
    const auto listed = json ("list_checkpoints", none());
    CHECK ((bool)listed["checkpoints"][0]["rendered"]);
    CHECK ((bool)listed["checkpoints"][1]["rendered"]);

    // Played for the user without opening it: the project stays at the quiet one.
    auto& audio = f.document->getCheckpointAudio();
    auto listening = [&] { return audio.getListening().value_or (project::Checkpoint {}).name; };
    CHECK (said (f.call (id, "play_checkpoint", object ({ { "checkpoint", "Loud" } }))).startsWith ("Playing"));
    CHECK (listening() == "Loud");
    CHECK (juce::roundToInt (f.session.getProject().mixer.master.volumeDb) == -12);
    CHECK_FALSE ((bool)f.call (id, "play_checkpoint", object ({ { "checkpoint", "quiet" } }))["isError"]);
    CHECK (listening() == "Quiet");
    CHECK (said (f.call (id, "stop", none())) == "Stopped.");
    CHECK (listening().isEmpty());
    CHECK ((bool)f.call (id, "play_checkpoint", object ({ { "checkpoint", "Mix Z" } }))["isError"]);

    // One with no sound yet: rendered first, then it plays.
    REQUIRE_FALSE ((bool)f.call (id, "create_checkpoint", object ({ { "name", "Again" } }))["isError"]);
    CHECK (said (f.call (id, "play_checkpoint", object ({ { "checkpoint", "Again" } }))).startsWith ("Rendering"));
    for (int i = 0; i < 1200 && listening() != "Again"; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    CHECK (listening() == "Again");
    f.document = nullptr;
}

TEST_CASE ("An agent plays one pattern on its own, or launches a clip launcher scene", "[ai][agents]")
{
    Fixture f (false);
    f.agents->setEnabled (true);
    const auto id = f.connect();
    const auto made =
        f.call (id, "run_commands",
                stepsOf ({ command ("pattern.add", object ({ { "name", "Groove" }, { "length", 3840 } }), "groove"),
                           command ("launcher.addTrack", object ({ { "name", "Jam" } }), "track"),
                           command ("launcher.addScene", object ({ { "name", "Drop" } }), "scene"),
                           command ("launcher.addPattern", object ({ { "track", "$track.track" },
                                                                     { "scene", "$scene.scene" },
                                                                     { "pattern", "$groove.pattern" },
                                                                     { "length", 3840 } })) }));
    INFO (said (made));
    REQUIRE_FALSE ((bool)made["isError"]);
    const auto& project = f.session.getProject();
    const auto pattern = (int)project.patterns.back().id.value;
    const auto scene = (int)project.launcher.scenes.back().id.value;
    const auto undoSteps = f.session.getHistory().getUndoDescriptions().size();

    const auto played = f.call (id, "play", object ({ { "pattern", pattern } }));
    INFO (said (played));
    CHECK_FALSE ((bool)played["isError"]);
    CHECK (f.session.getMode() == Session::Mode::pattern);
    CHECK (f.session.getCurrentPattern().value == (uint32_t)pattern);
    CHECK (f.session.isPlaying());
    CHECK_FALSE ((bool)f.call (id, "stop", none())["isError"]);

    const auto launched = f.call (id, "play", object ({ { "scene", scene } }));
    INFO (said (launched));
    CHECK_FALSE ((bool)launched["isError"]);
    CHECK (said (launched).contains ("Drop"));
    CHECK_FALSE ((bool)f.call (id, "stop", none())["isError"]);
    CHECK_FALSE (f.session.isPlaying());

    CHECK ((bool)f.call (id, "play", object ({ { "pattern", 9999 } }))["isError"]);
    CHECK ((bool)f.call (id, "play", object ({ { "scene", 9999 } }))["isError"]);
    CHECK ((bool)f.call (id, "play", object ({ { "pattern", pattern }, { "bars", "1" } }))["isError"]);
    CHECK (f.session.getHistory().getUndoDescriptions().size() == undoSteps); // playing changes nothing
}

TEST_CASE ("Agent interface: checkpoints are made, compared, switched to, renamed and removed",
           "[ai][agents][checkpoints]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto id = f.connect();
    auto json = [&] (const char* tool, const juce::var& arguments)
    { return juce::JSON::parse (said (f.call (id, tool, arguments))); };
    auto volume = [&] { return juce::roundToInt (f.session.getProject().mixer.master.volumeDb * 10.0f); };
    auto setVolume = [&] (double dB)
    {
        juce::String error;
        auto command = commands::CommandRegistry::get().create (
            "insert.set", object ({ { "insert", 1 }, { "volumeDb", dB } }), error);
        REQUIRE (command != nullptr);
        REQUIRE (f.session.getHistory().perform (std::move (command)).wasOk());
    };

    // Without a document (a host that has none), the tools say so.
    CHECK ((bool)f.call (id, "list_checkpoints", none())["isError"]);

    f.document = std::make_unique<ProjectDocument> (f.session, f.folder.root.getChildFile ("settings"));
    CHECK (json ("list_checkpoints", none())["note"].toString().contains ("untitled"));
    CHECK (
        said (f.call (id, "create_checkpoint", object ({ { "name", "Mix A" } }))).contains ("Save the project first"));

    REQUIRE (f.document->saveAs (f.folder.root.getChildFile ("Checkpointed")).wasOk());
    setVolume (-3.0);
    CHECK_FALSE ((bool)f.call (id, "create_checkpoint", object ({ { "name", "Mix A" } }))["isError"]);
    CHECK ((bool)f.call (id, "create_checkpoint", object ({ { "name", "mix a" } }))["isError"]); // taken
    setVolume (-6.0);

    // The project as it is now against Mix A.
    auto compared = json ("compare_checkpoints", object ({ { "from", "Mix A" } }));
    CHECK (compared["to"].toString() == "the project as it is now");
    REQUIRE (compared["differences"].size() == 1);
    CHECK (compared["differences"][0].toString() == "Mixer: Master: volume -3.0 dB -> -6.0 dB");

    // A switch never loses work that is in no checkpoint, unless told to.
    auto listed = json ("list_checkpoints", none());
    CHECK ((bool)listed["changesInNoCheckpoint"]);
    const auto refused = f.call (id, "switch_checkpoint", object ({ { "checkpoint", "Mix A" } }));
    CHECK ((bool)refused["isError"]);
    CHECK (said (refused).contains ("create_checkpoint first"));
    CHECK (volume() == -60);

    CHECK_FALSE ((bool)f.call (id, "create_checkpoint", object ({ { "name", "Mix B" } }))["isError"]);
    listed = json ("list_checkpoints", none());
    REQUIRE (listed["checkpoints"].size() == 2);
    CHECK (listed["checkpoints"][0]["name"].toString() == "Mix A");
    CHECK_FALSE ((bool)listed["checkpoints"][0]["current"]);
    CHECK ((bool)listed["checkpoints"][1]["current"]);
    CHECK_FALSE ((bool)listed["changesInNoCheckpoint"]);

    CHECK (said (f.call (id, "switch_checkpoint", object ({ { "checkpoint", "mix a" } }))).startsWith ("Now at"));
    CHECK (volume() == -30);
    CHECK (said (f.call (id, "switch_checkpoint", object ({ { "checkpoint", "Mix A" } }))).contains ("already"));
    // The agent that switched has seen the project: its next change isn't refused as news.
    juce::Array<juce::var> steps;
    steps.add (
        object ({ { "command", "insert.set" }, { "parameters", object ({ { "insert", 1 }, { "volumeDb", -9.0 } }) } }));
    CHECK_FALSE ((bool)f.call (id, "run_commands", object ({ { "steps", steps } }))["isError"]);
    CHECK (volume() == -90);
    CHECK (said (f.call (id, "switch_checkpoint", object ({ { "checkpoint", "Mix B" }, { "discard", true } })))
               .startsWith ("Now at the checkpoint Mix B"));
    CHECK (volume() == -60);

    compared = json ("compare_checkpoints", object ({ { "from", "Mix A" }, { "to", "Mix B" } }));
    CHECK (compared["differences"].size() == 1);
    CHECK (json ("compare_checkpoints", object ({ { "from", "Mix B" } }))["note"].toString() ==
           "These two are the same.");
    CHECK (said (f.call (id, "compare_checkpoints", object ({ { "from", "Mix C" } }))).contains ("Mix A, Mix B"));

    CHECK_FALSE (
        (bool)f.call (id, "rename_checkpoint", object ({ { "checkpoint", "Mix B" }, { "name", "Final" } }))["isError"]);
    CHECK (
        (bool)f.call (id, "rename_checkpoint", object ({ { "checkpoint", "Final" }, { "name", "Mix A" } }))["isError"]);
    CHECK_FALSE ((bool)f.call (id, "remove_checkpoint", object ({ { "checkpoint", "Mix A" } }))["isError"]);
    listed = json ("list_checkpoints", none());
    REQUIRE (listed["checkpoints"].size() == 1);
    CHECK (listed["checkpoints"][0]["name"].toString() == "Final");
    CHECK (volume() == -60);

    f.agents->setEnabled (false);
    f.document = nullptr;
}

TEST_CASE ("An agent is told when a plugin in its own process stops answering, and reloads it",
           "[ai][agents][sandbox][silent]")
{
    // Short waits for the plugin's process; back as they were afterwards.
    struct Patience
    {
        Patience()
        {
            auto& p = plugins::sandbox::SandboxPluginFormat::patience();
            p.state = p.prepare = p.answer = 700;
        }
        ~Patience() { plugins::sandbox::SandboxPluginFormat::patience() = saved; }
        Patience (const Patience&) = delete;
        Patience& operator= (const Patience&) = delete;
        plugins::sandbox::Patience saved = plugins::sandbox::SandboxPluginFormat::patience();
    } const patience;
    // The test plugin goes silent when asked for a setting's text while this says "silent".
    struct Silence
    {
        ~Silence() { set (""); }
        static void set (const char* value)
        {
#if JUCE_WINDOWS
            _putenv_s ("SPINUS_CRASH_TEST_TEXT", value);
#else
            setenv ("SPINUS_CRASH_TEST_TEXT", value, 1); // NOLINT(concurrency-mt-unsafe)
#endif
        }
    } const silence;

    Fixture f;
    // The engine knows the plugin, as a scan would have found it, and the user's list says where plugins run.
    plugins::ClapPluginFormat clap;
    juce::OwnedArray<juce::PluginDescription> found;
    const auto file = juce::File (SPINUS_BROKEN_PLUGINS_DIR).getChildFile ("crash-test.clap").getFullPathName();
    clap.findAllTypesForFile (found, file);
    REQUIRE (found.size() == 1);
    f.host.getEngine().getPluginManager().knownPluginList.addType (*found[0]);
    plugins::SandboxList list { f.folder.root.getChildFile ("run-separately.json") };
    auto* devices = dynamic_cast<engine::DefaultDeviceFactory*> (&f.session.getDeviceFactory());
    REQUIRE (devices != nullptr);
    devices->setRunSeparately (
        [&list] (const juce::PluginDescription& d)
        { return list.runsSeparately (plugins::SandboxList::keyOf (d.pluginFormatName, d.fileOrIdentifier), false); });
    f.session.setSandboxList (&list);

    f.listen();
    const auto id = f.connect();
    const auto textOf = [] (const juce::var& result) { return result["content"][0]["text"].toString(); };
    const auto change = [&] (const juce::String& stepsJson)
    { return f.call (id, "run_commands", object ({ { "steps", juce::JSON::parse (stepsJson) } })); };

    const auto added = change (
        R"([{"command": "channel.add", "parameters": {"name": "Bass", "instrument": {"kind": "stock", "stockType": "spinus.3x-osc"}}, "as": "bass"},
            {"command": "insert.addEffect", "parameters": {"insert": "$bass.insert", "device": {"kind": "plugin", "plugin":
               {"format": "CLAP", "name": "Crash Test", "manufacturer": "Spinus tests", "fileOrIdentifier": )" +
        juce::JSON::toString (file) + R"(}}}}])");
    INFO (textOf (added));
    REQUIRE_FALSE ((bool)added["isError"]);
    model::DeviceId device;
    for (auto& insert : f.session.getProject().mixer.inserts)
        for (auto& slot : insert.effects)
            device = slot.device.id;
    REQUIRE (device.isValid());
    const auto deviceArgument = [&] { return object ({ { "device", (int)device.value } }); };
    const auto setGain = [&]
    {
        return change (R"([{"command": "device.setParameters", "parameters": {"device": )" +
                       juce::String (device.value) + R"(, "text": {"Gain": "50 %"}}}])");
    };

    // Inside Spinus at first; the agent moves it into a process of its own.
    CHECK_FALSE ((bool)juce::JSON::parse (textOf (f.call (id, "device_settings", deviceArgument())))["ownProcess"]);
    auto moved = f.call (id, "reload_device", object ({ { "device", (int)device.value }, { "ownProcess", true } }));
    INFO (textOf (moved));
    CHECK_FALSE ((bool)moved["isError"]);
    CHECK (textOf (moved).contains ("in a process of its own"));
    CHECK (f.session.runsSeparately (device));
    CHECK ((bool)juce::JSON::parse (textOf (f.call (id, "device_settings", deviceArgument())))["ownProcess"]);
    CHECK_FALSE ((bool)setGain()["isError"]);

    // The plugin goes silent (its next process does): the change comes back with what happened, not never.
    Silence::set ("silent");
    CHECK_FALSE ((bool)f.call (id, "reload_device", deviceArgument())["isError"]);
    const auto start = juce::Time::getMillisecondCounter();
    const auto refused = setGain();
    CHECK (juce::Time::getMillisecondCounter() - start < 6000);
    INFO (textOf (refused));
    CHECK ((bool)refused["isError"]);
    CHECK (textOf (refused).contains ("Crash Test stopped answering, so Spinus switched it off"));
    CHECK (textOf (refused).contains ("Plugin problem: device " + juce::String (device.value)));
    CHECK (textOf (refused).contains ("reload_device"));

    // Reading its settings says the same, at once; the summary lists it; the song still has the device.
    const auto settings = f.call (id, "device_settings", deviceArgument());
    CHECK ((bool)settings["isError"]);
    CHECK (textOf (settings).contains ("stopped answering"));
    CHECK (textOf (settings).contains ("reload_device"));
    const auto summary = textOf (f.call (id, "song_summary", juce::var (new juce::DynamicObject())));
    CHECK (summary.contains ("device " + juce::String (device.value) + ": Crash Test stopped answering"));
    CHECK (f.session.getProject().findDevice (device) != nullptr);
    const auto stopped = f.session.getAdapter().getStoppedDevices();
    CHECK (std::find (stopped.begin(), stopped.end(), device) != stopped.end());

    // Reloaded once it answers again: it works as before.
    Silence::set ("");
    const auto reloaded = f.call (id, "reload_device", deviceArgument());
    INFO (textOf (reloaded));
    CHECK_FALSE ((bool)reloaded["isError"]);
    CHECK (f.session.getDeviceProblem (device).isEmpty());
    CHECK_FALSE ((bool)setGain()["isError"]);
    CHECK_FALSE ((bool)f.call (id, "device_settings", deviceArgument())["isError"]);

    // Back inside Spinus, and an unknown device.
    CHECK (textOf (f.call (id, "reload_device", object ({ { "device", (int)device.value }, { "ownProcess", false } })))
               .contains ("inside Spinus"));
    CHECK_FALSE (f.session.runsSeparately (device));
    CHECK (list.isKeptInside (plugins::SandboxList::keyOf ("CLAP", file)));
    CHECK ((bool)f.call (id, "reload_device", object ({ { "device", 999 } }))["isError"]);
}

TEST_CASE ("problem_plugins lists the plugins that did not load, with why, and tries them again", "[ai][agents]")
{
    Fixture f;
    f.agents->setEnabled (true);
    const auto id = f.connect();

    // No plugin list in this Spinus: said so.
    CHECK ((bool)f.call (id, "problem_plugins", juce::var (new juce::DynamicObject()))["isError"]);

    plugins::PluginCatalog catalog (f.folder.root.getChildFile ("settings"), f.folder.root);
    const auto guitar = f.folder.root.getChildFile ("Guitar.clap").getFullPathName();
    const auto synth = f.folder.root.getChildFile ("Synth.vst3").getFullPathName();
    catalog.getProblems().add (
        { "CLAP", guitar,
          "does not load: /usr/lib/libc.so.6: version `GLIBC_2.43' not found (required by " + guitar + ")",
          juce::Time (2026, 11, 9, 7, 0) });
    catalog.getProblems().add ({ "VST3", synth, "crashed while loading", juce::Time (2026, 11, 9, 7, 1) });
    f.session.getDeviceList().setCatalog (&catalog);
    const juce::ScopeGuard noCatalog { [&f] { f.session.getDeviceList().setCatalog (nullptr); } };

    // The list: name, format, file, why in plain words and the full message.
    const auto read = f.call (id, "problem_plugins", juce::var (new juce::DynamicObject()));
    REQUIRE_FALSE ((bool)read["isError"]);
    const auto answer = juce::JSON::parse (said (read));
    CHECK_FALSE ((bool)answer["scanning"]);
    REQUIRE (answer["problems"].size() == 2);
    const auto first = answer["problems"][0];
    CHECK (first["name"].toString() == "Guitar");
    CHECK (first["format"].toString() == "CLAP");
    CHECK (first["file"].toString() == guitar);
    CHECK (first["reason"].toString() == "needs a newer system library (GLIBC_2.43) than this Spinus has");
    CHECK (first["details"].toString().contains ("GLIBC_2.43"));
    CHECK (answer["problems"][1]["reason"].toString() == "crashed while loading");

    // Only files on the list can be tried again.
    CHECK ((bool)f.call (id, "problem_plugins", object ({ { "retry", "/elsewhere/Other.clap" } }))["isError"]);
    CHECK (f.retriedPlugins.isEmpty());

    // Try one again: off the list, and a scan starts; while it runs the list isn't read, nor another retry.
    const auto retried = f.call (id, "problem_plugins", object ({ { "retry", guitar } }));
    REQUIRE_FALSE ((bool)retried["isError"]);
    CHECK ((bool)juce::JSON::parse (said (retried))["scanning"]);
    CHECK (f.retriedPlugins == juce::StringArray { guitar });
    CHECK_FALSE (catalog.getProblems().contains ("CLAP", guitar));
    CHECK (catalog.getProblems().contains ("VST3", synth));
    CHECK ((bool)juce::JSON::parse (
        said (f.call (id, "problem_plugins", juce::var (new juce::DynamicObject()))))["scanning"]);
    CHECK ((bool)f.call (id, "problem_plugins", object ({ { "retry", "all" } }))["isError"]);

    // The scan is over: "all" tries every one again.
    f.pluginScanning = false;
    REQUIRE_FALSE ((bool)f.call (id, "problem_plugins", object ({ { "retry", "all" } }))["isError"]);
    CHECK (f.retriedPlugins.isEmpty()); // every one
    CHECK (catalog.getProblems().getAll().empty());

    // Not read-only (retry changes the list), and nothing in the song is replaced.
    const auto tools = f.request ("POST", Fixture::rpc ("tools/list"), id).json["result"]["tools"];
    bool listed = false;
    for (auto& t : *tools.getArray())
        if (t["name"].toString() == "problem_plugins")
        {
            listed = true;
            CHECK_FALSE ((bool)t["annotations"]["readOnlyHint"]);
            CHECK_FALSE ((bool)t["annotations"]["destructiveHint"]);
        }
    CHECK (listed);
}

TEST_CASE ("An agent can check and retry a failed autosave with AI off", "[ai][agents][save-safety]")
{
    Fixture f (false);
    f.agents->setEnabled (true);
    const auto id = f.connect();
    const auto settings = f.folder.root.getChildFile ("settings");
    f.document = std::make_unique<ProjectDocument> (f.session, settings);
    REQUIRE (settings.createDirectory());
    const auto blocked = settings.getChildFile ("Unsaved");
    REQUIRE (blocked.replaceWithText ("blocked"));
    REQUIRE_FALSE ((bool)f.call (id, "run_commands", tempo (145))["isError"]);
    REQUIRE ((bool)f.call (id, "retry_autosave", none())["isError"]);
    const auto status = juce::JSON::parse (said (f.call (id, "autosave_status", none())));
    CHECK (status["error"].toString().isNotEmpty());
    CHECK (status["lastAutosave"].toString().isEmpty());
    REQUIRE (blocked.deleteFile());
    const auto ok = juce::JSON::parse (said (f.call (id, "retry_autosave", none())));
    CHECK (ok["error"].toString().isEmpty());
    CHECK (ok["lastAutosave"].toString().isNotEmpty());
    CHECK (f.document->hasUnsavedEdits());
}

TEST_CASE ("Agents can discover Wingfret playing instructions before adding a channel", "[ai][agents][wingfret]")
{
    Fixture f (false);
    f.agents->setEnabled (true);
    const auto id = f.connect();
    plugins::PluginCatalog catalog (f.folder.root.getChildFile ("settings"), f.folder.root);
    juce::PluginDescription guitar;
    guitar.name = "Wingfret Guitars";
    guitar.manufacturerName = "Wingfret";
    guitar.pluginFormatName = "CLAP";
    guitar.fileOrIdentifier = f.folder.root.getChildFile ("Wingfret Guitars.clap").getFullPathName();
    guitar.isInstrument = true;
    catalog.getKnownPlugins().addType (guitar);
    f.session.getDeviceList().setCatalog (&catalog);
    const juce::ScopeGuard noCatalog { [&f] { f.session.getDeviceList().setCatalog (nullptr); } };
    const auto result = f.call (id, "learned_instruments", object ({ { "find", "Wingfret" }, { "keys", true } }));
    const auto list = juce::JSON::parse (result["content"][0]["text"].toString());
    REQUIRE (list.size() == 1);
    const auto keys = list[0]["keys"];
    CHECK (keys["howToPlay"].toString().contains ("CC4"));
    CHECK (keys["modes"][2]["name"].toString() == "Noctule");
    CHECK ((int)keys["modes"][2]["plays"][0][0] == 25);
    CHECK (keys["modes"][6]["special"][2]["what"].toString() == "chuck");
}
