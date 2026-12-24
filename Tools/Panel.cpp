// Draws the plugin's panel to an image without a host. Usage: LustrePanel out.png|out.jpg [scale, 0.5 .. 3]
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"

int main (int argc, char** argv)
{
    if (argc < 2) return 2;
    juce::ScopedJuceInitialiser_GUI init;
    LustreAudioProcessor proc;
    proc.setPlayConfigDetails (2, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);
    auto set = [&] (const char* id, float v) { auto* p = proc.apvts.getParameter (id); p->setValueNotifyingHost (p->convertTo0to1 (v)); };
    set (ParamIDs::redOn, 1.0f);
    set (ParamIDs::blueOn, 1.0f);
    set (ParamIDs::red, 18.0f);
    set (ParamIDs::blue, 22.0f);
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditorIfNeeded());
    juce::MessageManager::getInstance()->runDispatchLoopUntil (500);
    const float scale = argc > 2 ? juce::jlimit (0.5f, 3.0f, juce::String (argv[2]).getFloatValue()) : 2.0f;
    const auto image = ed->createComponentSnapshot (ed->getLocalBounds(), true, scale);
    const auto file = juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[1]));
    file.deleteFile();
    bool ok = false;
    {
        juce::FileOutputStream os (file);
        juce::JPEGImageFormat jpg; jpg.setQuality (0.6f);
        juce::PNGImageFormat png;
        juce::ImageFileFormat& format = file.hasFileExtension ("jpg") ? (juce::ImageFileFormat&) jpg : png;
        ok = os.openedOk() && format.writeImageToStream (image, os);
    }
    ed.reset();
    return ok ? 0 : 1;
}
