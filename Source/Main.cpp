#include "MainComponent.h"

void boostProcessPerformance(); // WinPerformance.cpp

// Napló az exe mellé (VstHost.log), hogy látszódjon, hol áll meg / omlik össze.
static std::unique_ptr<juce::FileLogger> gLogger;

static void logLine (const juce::String& s)
{
    juce::Logger::writeToLog (juce::Time::getCurrentTime().toString (false, true, true, true) + "  " + s);
}

static void crashHandler (void*)
{
    logLine ("CRASH! Stack:\n" + juce::SystemStats::getStackBacktrace());
}

class VstHostApplication : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return JUCE_APPLICATION_NAME_STRING; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override          { return true; }

    void initialise (const juce::String&) override
    {
        auto logFile = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("VstHost.log");
        if (! logFile.getParentDirectory().hasWriteAccess())
            logFile = juce::File::getSpecialLocation (juce::File::userDesktopDirectory).getChildFile ("VstHost.log");

        gLogger = std::make_unique<juce::FileLogger> (logFile, "VST Host naplo", 1024 * 1024);
        juce::Logger::setCurrentLogger (gLogger.get());
        juce::SystemStats::setApplicationCrashHandler (crashHandler);

        logLine ("Indulas: " + juce::SystemStats::getOperatingSystemName());
        boostProcessPerformance();
        try
        {
            mainWindow = std::make_unique<MainWindow> (getApplicationName());
            logLine ("Foablak kesz.");
        }
        catch (const std::exception& e)
        {
            logLine (juce::String ("Kivetel inditaskor: ") + e.what());
            throw;
        }
    }

    void shutdown() override
    {
        logLine ("Leallas.");
        mainWindow = nullptr;
        juce::Logger::setCurrentLogger (nullptr);
        gLogger = nullptr;
    }

    void systemRequestedQuit() override { quit(); }

    class MainWindow : public juce::DocumentWindow
    {
    public:
        explicit MainWindow (const juce::String& name)
            : DocumentWindow (name, juce::Colours::darkgrey, DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            logLine ("MainComponent letrehozasa...");
            setContentOwned (new MainComponent(), true);
            logLine ("MainComponent kesz.");
            setResizable (true, true);
            setResizeLimits (900, 650, 4000, 3000);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
            toFront (true);
        }

        void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    };

private:
    std::unique_ptr<MainWindow> mainWindow;
};

START_JUCE_APPLICATION (VstHostApplication)
