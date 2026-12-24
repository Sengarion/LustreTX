// Loads the built plugin binaries the way a DAW does and exercises them.
//   LustreHostTest vst3 "<path to Lustre TX.vst3>"
//   LustreHostTest clap "<path to Lustre TX.clap>"
// Checks: loads, reports I/O and latency, processes audio (finite output, level sane),
// parameters enumerate, state save -> change -> restore round-trips.
#include <juce_audio_processors/juce_audio_processors.h>
#include <clap/clap.h>
#include <cstdio>
#include <vector>
#include <cmath>

// Optional cross-version fixture. Run installed and candidate bundles in
// separate host processes so their matching IDs cannot affect discovery.
static juce::File fixture;
static bool capture = false;
static int fails = 0;
#define CHECK(c, msg) do { if (c) std::printf ("  ok    %s\n", msg); else { std::printf ("  FAIL  %s\n", msg); ++fails; } } while (0)

struct LatencyCase { int rate, normal; };
static constexpr LatencyCase latencyCases[] {
#if LUSTRE_FEEDBACK_MODE == 4
    { 44100, 3443 }, { 48000, 3749 }, { 96000, 7428 }, { 192000, 14782 }
#else
    { 44100, 363 }, { 48000, 389 }, { 96000, 708 }, { 192000, 1342 }
#endif
};

static bool isDelayedImpulse (const float* samples, int delay)
{
    for (int i = 0; i < 2048; ++i)
    {
        const float expected = i == delay ? 0.25f : 0.0f;
        if (! std::isfinite (samples[i]) || std::abs (samples[i] - expected) > 1.0e-6f) return false;
    }
    return true;
}

static int testVst3 (const juce::String& path)
{
    juce::ScopedJuceInitialiser_GUI init;
    juce::VST3PluginFormat fmt;
    juce::OwnedArray<juce::PluginDescription> descs;
    fmt.findAllTypesForFile (descs, path);
    CHECK (descs.size() == 1, "VST3 bundle exposes one plugin");
    if (descs.isEmpty()) return 1;
    std::printf ("  name '%s', vendor '%s', version %s, %d in / %d out\n", descs[0]->name.toRawUTF8(),
                 descs[0]->manufacturerName.toRawUTF8(), descs[0]->version.toRawUTF8(),
                 descs[0]->numInputChannels, descs[0]->numOutputChannels);
    CHECK (descs[0]->version == (capture ? "2.3.3" : LUSTRE_VERSION), "VST3 version matches build");
    juce::String err;
    auto p = fmt.createInstanceFromDescription (*descs[0], 48000.0, 2048, err);
    CHECK (p != nullptr, "instantiates");
    if (! p) { std::printf ("  error: %s\n", err.toRawUTF8()); return 1; }

    for (const auto& test : latencyCases)
    {
        const double sr = test.rate;
        p->setPlayConfigDetails (2, 2, sr, 2048);
        p->prepareToPlay (sr, 2048);
        juce::AudioBuffer<float> buf (2, 2048); juce::MidiBuffer midi;
        double maxAbs = 0; bool finite = true;
        for (int b = 0; b < 200; ++b)
        {
            for (int i = 0; i < 2048; ++i)
            {
                const float s = 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 100.0 * (b * 2048 + i) / sr);
                buf.setSample (0, i, s); buf.setSample (1, i, s);
            }
            p->processBlock (buf, midi);
            for (int c = 0; c < 2; ++c) for (int i = 0; i < 2048; ++i)
            {
                const float v = buf.getSample (c, i);
                finite &= std::isfinite (v); maxAbs = std::max (maxAbs, (double) std::abs (v));
            }
        }
        CHECK (p->getLatencySamples() == test.normal, "VST3 reported delay matches sample rate");
        p->releaseResources();
        std::printf ("  %.0f Hz: latency %d samples, output peak %.2f dBFS\n", sr, p->getLatencySamples(),
                     juce::Decibels::gainToDecibels ((float) maxAbs));
        CHECK (finite && maxAbs > 0.1 && maxAbs < 2.0, "processes audio (finite, sane level)");
    }

    auto params = p->getParameters();
    std::printf ("  %d parameters\n", params.size());
    constexpr int expected = 18;
    CHECK (params.size() == expected || params.size() == expected + 1, "expected parameters plus optional host bypass");
    juce::MemoryBlock state; p->getStateInformation (state);
    const float orig = params[0]->getValue();
    params[0]->setValueNotifyingHost (orig > 0.5f ? 0.1f : 0.9f);
    p->setStateInformation (state.getData(), (int) state.getSize());
    CHECK (std::abs (params[0]->getValue() - orig) < 1e-4f, "state save/restore round-trips");
    CHECK (p->hasEditor(), "has editor");
    auto set = [&] (const juce::String& name, float value)
    {
        for (auto* param : params)
            if (param->getName (64) == name)
            {
                param->setValueNotifyingHost (value);
                return true;
            }
        return false;
    };
    {
        // Deliver parameter queues before restarting with the requested setup.
        p->prepareToPlay (48000, 2048);
        if (fixture != juce::File{})
        {
            if (capture)
            {
                CHECK (set ("Red", 0.8f) && set ("Blue", 0.4f) && set ("Blue On", 1.0f)
                       && set ("Drive", 0.6f) && set ("Crystal Drive", 1.0f), "set legacy VST3 parameters");
                juce::AudioBuffer<float> silent (2, 2048);
                silent.clear();
                juce::MidiBuffer events;
                p->processBlock (silent, events);
                juce::MemoryBlock saved;
                p->getStateInformation (saved);
                CHECK (saved.getSize() && fixture.replaceWithData (saved.getData(), saved.getSize()), "save v2 VST3 fixture");
            }
            else
            {
                juce::MemoryBlock legacy;
                if (!fixture.loadFileAsData (legacy) || !legacy.getSize()) return 1;
                p->setStateInformation (legacy.getData(), (int) legacy.getSize());
            }
            for (const auto& item : std::initializer_list<std::pair<const char*,float>> {
                {"Red",0.8f},{"Blue",0.4f},{"Blue On",1.f},{"Drive",0.6f},{"Crystal Drive",1.f}})
            {
                bool match = false;
                for (auto* param : params)
                    if (param->getName (64) == item.first)
                        match = std::abs (param->getValue() - item.second) < 0.0001f;
                CHECK (match, item.first);
            }
        }
        CHECK (set ("Blend", 0), "set VST3 dry path");
        CHECK (! set ("Low Latency", 1.0f), "no Low Latency parameter (removed in 2.1.0)");
        juce::AudioBuffer<float> audio (2, 2048);
        juce::MidiBuffer midi;
        audio.clear();
        p->processBlock (audio, midi);
        p->releaseResources();
        for (const auto& test : latencyCases)
        {
            p->prepareToPlay (test.rate, 2048);
            audio.clear();
            for (int c = 0; c < 2; ++c) audio.setSample (c, 0, 0.25f);
            const int delay = test.normal;
            for (int j = 0; j <= delay; j += 2048)
            {
                if (j) audio.clear();
                p->processBlock (audio, midi);
                if (j + 2048 <= delay) CHECK (audio.getMagnitude (0, 2048) < 1e-6f, "no early VST3 impulse");
            }
            std::printf ("  VST3 %d Hz, expected %d, reported %d samples\n", test.rate, delay, p->getLatencySamples());
            CHECK (p->getLatencySamples() == delay && isDelayedImpulse (audio.getReadPointer (0), delay % 2048)
                   && isDelayedImpulse (audio.getReadPointer (1), delay % 2048), "first VST3 dry impulse on both channels");
            p->releaseResources();
        }
    }
    return 0;
}

static int testClap (const char* path)
{
    static juce::DynamicLibrary lib;   // stays loaded until the end
    const bool loaded = lib.open (juce::String::fromUTF8 (path));
    CHECK (loaded, "CLAP binary loads");
    if (! loaded) return 1;
    auto* entry = (const clap_plugin_entry_t*) lib.getFunction ("clap_entry");
    CHECK (entry != nullptr, "exports clap_entry");
    if (! entry) return 1;
    std::printf ("  CLAP version %u.%u.%u\n", entry->clap_version.major, entry->clap_version.minor, entry->clap_version.revision);
    CHECK (entry->init (path), "entry init");
    auto* fac = (const clap_plugin_factory_t*) entry->get_factory (CLAP_PLUGIN_FACTORY_ID);
    CHECK (fac && fac->get_plugin_count (fac) == 1, "factory exposes one plugin");
    if (! fac) return 1;
    auto* d = fac->get_plugin_descriptor (fac, 0);
    std::printf ("  id '%s', name '%s', vendor '%s', version '%s'\n", d->id, d->name, d->vendor, d->version);
    CHECK (std::string (d->id) == LUSTRE_PLUGIN_ID, "plugin id");
    CHECK (d->version && std::string (d->version) == (capture ? "2.3.3" : LUSTRE_VERSION), "CLAP version matches build");

    struct Callbacks { int restarts = 0, changes = 0; bool pending = false; } callbacks;
    clap_host_t host {};
    host.host_data = &callbacks;
    host.clap_version = CLAP_VERSION; host.name = "LustreHostTest"; host.vendor = "test"; host.url = ""; host.version = "1";
    host.get_extension = [] (const clap_host_t*, const char* id) -> const void*
    {
        static const clap_host_latency_t latency {
            [] (const clap_host_t* h) { ++static_cast<Callbacks*> (h->host_data)->changes; }
        };
        return std::strcmp (id, CLAP_EXT_LATENCY) == 0 ? &latency : nullptr;
    };
    host.request_restart = [] (const clap_host_t* h) { ++static_cast<Callbacks*> (h->host_data)->restarts; };
    host.request_process = [] (const clap_host_t*) {};
    host.request_callback = [] (const clap_host_t* h) { static_cast<Callbacks*> (h->host_data)->pending = true; };

    juce::ScopedJuceInitialiser_GUI init;   // the wrapper expects a message thread
    const clap_plugin_t* pl = fac->create_plugin (fac, &host, d->id);
    CHECK (pl != nullptr, "create_plugin");
    if (! pl) return 1;
    CHECK (pl->init (pl), "plugin init");
    CHECK (pl->activate (pl, 48000.0, 32, 2048), "activate @ 48 kHz");
    CHECK (pl->start_processing (pl), "start_processing");

    auto* lat = (const clap_plugin_latency_t*) pl->get_extension (pl, CLAP_EXT_LATENCY);
    if (lat) std::printf ("  latency %u samples\n", lat->get (pl));
    auto* prm = (const clap_plugin_params_t*) pl->get_extension (pl, CLAP_EXT_PARAMS);
    CHECK (prm && prm->count (pl) == 18, "expected CLAP parameter count");

    std::vector<float> inL (2048), inR (2048), outL (2048), outR (2048);
    float* ins[2] { inL.data(), inR.data() }; float* outs[2] { outL.data(), outR.data() };
    clap_audio_buffer_t ib {}, ob {};
    ib.data32 = ins; ib.channel_count = 2; ob.data32 = outs; ob.channel_count = 2;
    clap_input_events_t ie {}; ie.size = [] (const clap_input_events_t*) -> uint32_t { return 0; };
    ie.get = [] (const clap_input_events_t*, uint32_t) -> const clap_event_header_t* { return nullptr; };
    clap_output_events_t oe {}; oe.try_push = [] (const clap_output_events_t*, const clap_event_header_t*) { return true; };
    clap_process_t pr {}; pr.frames_count = 2048; pr.audio_inputs = &ib; pr.audio_outputs = &ob;
    pr.audio_inputs_count = 1; pr.audio_outputs_count = 1; pr.in_events = &ie; pr.out_events = &oe; pr.steady_time = -1;
    double maxAbs = 0; bool finite = true;
    for (int b = 0; b < 200; ++b)
    {
        for (int i = 0; i < 2048; ++i) inL[i] = inR[i] = 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 100.0 * (b * 2048 + i) / 48000.0);
        pl->process (pl, &pr);
        for (int i = 0; i < 2048; ++i) { finite &= std::isfinite (outL[i]); maxAbs = std::max (maxAbs, (double) std::abs (outL[i])); }
    }
    std::printf ("  output peak %.2f dBFS\n", 20 * std::log10 (std::max (maxAbs, 1e-9)));
    CHECK (finite && maxAbs > 0.1 && maxAbs < 2.0, "processes audio (finite, sane level)");

    auto* st = (const clap_plugin_state_t*) pl->get_extension (pl, CLAP_EXT_STATE);
    CHECK (st != nullptr, "state extension");
    if (st)
    {
        std::vector<uint8_t> blob;
        clap_ostream_t os {}; os.ctx = &blob;
        os.write = [] (const clap_ostream_t* s, const void* buf, uint64_t n) -> int64_t {
            auto* v = (std::vector<uint8_t>*) s->ctx; v->insert (v->end(), (const uint8_t*) buf, (const uint8_t*) buf + n); return (int64_t) n; };
        CHECK (st->save (pl, &os) && ! blob.empty(), "state save");
        struct R { std::vector<uint8_t>* v; size_t pos = 0; } rd { &blob };
        clap_istream_t is {}; is.ctx = &rd;
        is.read = [] (const clap_istream_t* s, void* buf, uint64_t n) -> int64_t {
            auto* r = (R*) s->ctx; const size_t k = std::min<size_t> (n, r->v->size() - r->pos);
            std::memcpy (buf, r->v->data() + r->pos, k); r->pos += k; return (int64_t) k; };
        CHECK (st->load (pl, &is), "state load");
        // A failed load must be visible to the host without mutating the
        // parameter tree. Compare the complete saved bytes after each failure.
        auto rejected = [&] (std::vector<uint8_t> invalid)
        {
            rd = { &invalid, 0 };
            const bool accepted = st->load (pl, &is);
            std::vector<uint8_t> after;
            os.ctx = &after;
            const bool unchanged = st->save (pl, &os) && after == blob;
            os.ctx = &blob;
            rd = { &blob, 0 };
            return ! accepted && unchanged;
        };
        CHECK (rejected ({}), "empty state rejected without changing settings");
        CHECK (rejected (std::vector<uint8_t> (8193, 0xa5)), "invalid binary rejected without changing settings");
        CHECK (rejected (std::vector<uint8_t> (blob.begin(), blob.begin() + blob.size() / 2)),
               "truncated state rejected without changing settings");
        for (const auto* tag : { "DifferentPlugin", "LustreTX" })
        {
            juce::XmlElement xml (tag);
            if (xml.hasTagName ("DifferentPlugin")) xml.createNewChildElement ("PARAM");
            juce::MemoryBlock bytes;
            juce::AudioProcessor::copyXmlToBinary (xml, bytes);
            auto* begin = static_cast<const uint8_t*> (bytes.getData());
            CHECK (rejected (std::vector<uint8_t> (begin, begin + bytes.getSize())),
                   "foreign or empty XML rejected without changing settings");
        }
        CHECK (st->load (pl, &is), "valid state loads again after rejected chunks");
    }
    CHECK (lat && lat->get (pl) == latencyCases[1].normal, "initial CLAP latency");
    if (prm && lat)
    {
        auto send = [&] (const char* name, double value)
        {
            clap_param_info_t info {};
            for (uint32_t i = 0; i < prm->count (pl); ++i)
            {
                if (! prm->get_info (pl, i, &info) || std::strcmp (info.name, name) != 0) continue;
                clap_event_param_value_t event {};
                event.header.size = sizeof (event);
                event.header.type = CLAP_EVENT_PARAM_VALUE;
                event.param_id = info.id;
                event.cookie = info.cookie;
                event.note_id = event.port_index = event.channel = event.key = -1;
                event.value = value;
                clap_input_events_t events {};
                events.ctx = &event;
                events.size = [] (const clap_input_events_t*) -> uint32_t { return 1; };
                events.get = [] (const clap_input_events_t* list, uint32_t) -> const clap_event_header_t*
                {
                    return &static_cast<const clap_event_param_value_t*> (list->ctx)->header;
                };
                prm->flush (pl, &events, &oe);
                return true;
            }
            return false;
        };
        if (fixture != juce::File{} && st)
        {
            if (capture)
            {
                for (const auto& item : std::initializer_list<std::pair<const char*,double>> {
                    {"Red",0.8},{"Blue",0.4},{"Blue On",1.0},{"Drive",0.6},{"Crystal Drive",1.0}})
                {
                    clap_param_info_t info {};
                    for (uint32_t i = 0; i < prm->count (pl); ++i)
                        if (prm->get_info (pl,i,&info) && !std::strcmp (info.name, item.first))
                            CHECK (send (info.name, info.min_value + item.second * (info.max_value-info.min_value)), "set legacy CLAP parameter");
                }
                juce::MemoryBlock saved;
                clap_ostream_t stream {};
                stream.ctx = &saved;
                stream.write = [] (const clap_ostream_t* o, const void* data, uint64_t n) -> int64_t
                { static_cast<juce::MemoryBlock*> (o->ctx)->append (data, n); return (int64_t)n; };
                CHECK (st->save (pl,&stream) && saved.getSize() && fixture.replaceWithData (saved.getData(),saved.getSize()), "save v2 CLAP fixture");
            }
            else
            {
                juce::FileInputStream file (fixture);
                if (!file.openedOk()) return 1;
                clap_istream_t stream {};
                stream.ctx = &file;
                stream.read = [] (const clap_istream_t* o, void* data, uint64_t n) -> int64_t
                { return static_cast<juce::FileInputStream*> (o->ctx)->read (data, (int) std::min<uint64_t> (n, 8192)); };
                CHECK (st->load (pl, &stream), "load v2 CLAP fixture");
            }
            for (const auto& item : std::initializer_list<std::pair<const char*,double>> {
                {"Red",0.8},{"Blue",0.4},{"Blue On",1.0},{"Drive",0.6},{"Crystal Drive",1.0}})
            {
                bool match = false;
                clap_param_info_t info {};
                for (uint32_t i = 0; i < prm->count (pl); ++i)
                    if (prm->get_info (pl,i,&info) && !std::strcmp (info.name, item.first))
                    {
                        double value = 0;
                        match = prm->get_value (pl,info.id,&value)
                             && std::abs ((value-info.min_value)/(info.max_value-info.min_value) - item.second) < 0.0001;
                    }
                CHECK (match, item.first);
            }
        }
        CHECK (send ("Blend", 0), "set CLAP dry path");
        {
            callbacks.changes = callbacks.restarts = 0;
            const auto oldDelay = lat->get (pl);
            CHECK (! send ("Low Latency", 1) && oldDelay == latencyCases[1].normal, "no Low Latency parameter");
            for (const auto& test : latencyCases)
            {
                pl->stop_processing (pl);
                pl->deactivate (pl);
                callbacks.changes = 0;
                if (! pl->activate (pl, test.rate, 32, 2048)) return 1;
                const int delay = test.normal;
                std::printf ("  CLAP %d Hz, expected %d, reported %u samples\n", test.rate, delay, lat->get (pl));
                CHECK (lat->get (pl) == (uint32_t) delay, "CLAP reported delay matches sample rate");
                if (! pl->start_processing (pl)) return 1;
                std::fill (inL.begin(), inL.end(), 0.0f);
                std::fill (inR.begin(), inR.end(), 0.0f);
                inL[0] = inR[0] = 0.25f;
                for (int j = 2048; j <= delay; j += 2048)
                {
                    CHECK (pl->process (pl, &pr) != CLAP_PROCESS_ERROR && isDelayedImpulse (outL.data(), -1)
                           && isDelayedImpulse (outR.data(), -1), "no early CLAP impulse");
                    inL[0] = inR[0] = 0;
                }
                CHECK (pl->process (pl, &pr) != CLAP_PROCESS_ERROR && isDelayedImpulse (outL.data(), delay % 2048)
                       && isDelayedImpulse (outR.data(), delay % 2048), "first CLAP dry impulse on both channels");
            }
        }
    }
    pl->stop_processing (pl);
    pl->deactivate (pl);
    pl->destroy (pl);
    entry->deinit();
    return 0;
}

int main (int argc, char** argv)
{
    if (argc < 3) { std::printf ("usage: LustreHostTest vst3|clap <path>\n"); return 2; }
    if (argc == 5)
    {
        capture = std::string (argv[3]) == "capture";
        if (!capture && std::string (argv[3]) != "recall") return 2;
        fixture = juce::File::getCurrentWorkingDirectory().getChildFile (argv[4]);
    }
    const std::string kind = argv[1];
    std::printf ("== %s: %s\n", kind.c_str(), argv[2]);
    if (kind != "vst3" && kind != "clap") return 2;
    const int result = kind == "vst3" ? testVst3 (argv[2]) : testClap (argv[2]);
    if (result != 0 && fails == 0) ++fails;
    std::printf ("%s (%d failures)\n", fails == 0 ? "PASS" : "FAIL", fails);
    return fails == 0 ? 0 : 1;
}
