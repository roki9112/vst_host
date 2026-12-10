# VST Host (JUCE, C++)

Egyablakos VST2/VST3 host ASIO-val, dry/wet keveréssel, MIDI learnnel és e-dob támogatással.

## Funkciók

- **VST3 és VST2** pluginok keresése és betöltése (VST2-höz SDK kell, lásd lent)
- **ASIO** (valamint WASAPI/DirectSound): driver, bemeneti és kimeneti csatornapárok, mintavétel, buffer az *Audio / MIDI* fülön
- **Keverő:**
  - *Bejövő hang (playback)*: a bemenet közvetlenül a kimenetre (monitor)
  - *Plugin*: a plugin kimenete
  - *Master*
  - *Bemenet a pluginba*: effekt pluginnál be, hangszernél ki (hangszer betöltésekor magától kikapcsol)
  - *Bypass*, IN/OUT szintmérő
- **MIDI learn:** paraméterenként *Learn*, majd a MIDI kontroller mozgatása (CC 0–127 vagy pitch bend).
  - *Érintéses tanulás*: kattints rá, tekerd meg a gombot a plugin ablakában, aztán a kontrollert
  - Szűrés név szerint, *Hozzárendelt CC a pluginnak is* kapcsoló
- **E-dob:**
  - Bemeneti MIDI csatorna szűrése, kimeneti csatorna átírása
  - Pad → hang átírás (bármely hangra vagy némításra; a polifon aftertouch, vagyis a cintányér-elfojtás is átíródik)
  - *Pad tanulás*: ütsz egyet, és a lista a padhoz ugrik
  - Velocity görbe, áthallás szűrő (a minimális velocity alatti ütések kiesnek)
  - Ütésjelző a listában
  - A hi-hat pedál (CC4) változatlanul megy a pluginnak
- **Session mentése/megnyitása** (`.vsthost`): plugin, állapota, MIDI learn, dob mapping, keverő. Kilépéskor automatikusan elmenti, és induláskor visszatölti.
- Képernyő-billentyűzet a teszteléshez

## Fordítás (Windows, Visual Studio 2022)

```
git clone https://github.com/juce-framework/JUCE.git   (vagy hagyd, a CMake letölti)
cmake -B build -G "Visual Studio 17 2022" -DVST2_SDK_PATH="C:/SDKs/VST2_SDK"
cmake --build build --config Release
```

Az exe helye: `build/VstHost_artefacts/Release/VST Host.exe`

- **ASIO:** a JUCE már tartalmazza az ASIO SDK-t, külön letöltés nem kell. Ha nincs ASIO-s hangkártyád, ASIO4ALL vagy FlexASIO is jó.
- **VST2:** a GitHub Actions build magától letölti a fejléceket (R-Tur/VST_SDK_2.4). Kézi fordításnál: `git clone https://github.com/R-Tur/VST_SDK_2.4.git` és `-DVST2_SDK_PATH=<ez a mappa>`.
- A Steinberg már nem terjeszti a VST2 SDK-t. Ha megvan (pl. egy régi `vstsdk3610`/`VST2_SDK` csomagból), a `VST2_SDK_PATH` olyan mappára mutasson, amelyben a `pluginterfaces/vst2.x/aeffect.h` található. Enélkül a program csak VST3-at kezel.

## Használat

1. *Audio / MIDI* fül: válaszd az ASIO drivert, a be- és kimeneti csatornákat, és pipáld be az e-dob vagy kontroller MIDI bemenetét.
2. *Plugin keresés* fül: **Options → Scan for new or updated VST3 plug-ins**. Az a plugin, amelyik összeomlasztja a keresést, a következő indításkor feketelistára kerül.
3. Fent válaszd ki a plugint, majd **Betöltés**. A plugin ablaka magától megnyílik.
4. E-dobhoz:
   - A dob modul általában a 10-es csatornán küld
   - Ha a pad hangjai nem egyeznek a dob plugin mapjével, írd át az *E-dob* fülön
   - A modul saját helyi hangját kapcsold ki (Local Off), vagy halkítsd le
