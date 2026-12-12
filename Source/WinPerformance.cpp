// Windows teljesítmény-beállítások. Szándékosan JuceHeader nélkül, hogy a
// windows.h ne ütközzön a JUCE típusneveivel.
#ifdef _WIN32
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>

void boostProcessPerformance()
{
    // Magas prioritású folyamat: kevesebb recsegés, ha a gép más munkát is végez
    SetPriorityClass (GetCurrentProcess(), HIGH_PRIORITY_CLASS);

    // EcoQoS / energiatakarékos visszafogás kikapcsolása (Windows 10 1709+ / 11),
    // hogy háttérben vagy kis ablakban se lassítsa le a Windows a programot
    PROCESS_POWER_THROTTLING_STATE state {};
    state.Version     = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    state.StateMask   = 0; // 0 = nincs visszafogás
    SetProcessInformation (GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof (state));
}
#else
void boostProcessPerformance() {}
#endif
