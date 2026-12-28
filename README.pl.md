# GeoSzkic

<img src="packaging/icon/icon.png" width="96" alt="GeoSzkic">

[English](README.md) | **Polski**

Natywny program dla geodetów do pracy z rysunkami DXF. Pokazuje rysunek, rozbija poligony na linie, obsługuje punkty pomiarowe i rozmieszcza ich numery na szkicu tak, żeby nie wchodziły na linie, a potem drukuje w skali. Służy do drobnych prac, dla których nie warto uruchamiać pełnego programu GIS. Do wersji 0.2.0 nazywał się geoTools.

| | |
|---|---|
| Język | C++20 |
| Interfejs | Qt 6 Widgets (po polsku) |
| Przeliczanie współrzędnych | PROJ |
| Budowanie | CMake 3.21+, Ninja |
| Platforma | macOS na procesorach Apple, 64-bitowy Windows 10 (1809) lub nowszy, testowany automatycznie na Windows Server 2022; Linux nie był testowany |
| Używane wersje | macOS: Qt 6.12.1, PROJ 9.9.1, Apple Clang 21. Windows: Qt 6.8.3, Visual Studio 2022 |

## Funkcje

- **Podgląd** z włączaniem warstw; prawy przycisk na warstwie pozwala poznać łączną długość jej linii, pokazać tylko ją, usunąć albo wyeksportować; kilka warstw można zapisać do jednego DXF
- **Wygląd warstw**: grubości i rodzaje linii z DXF, własny kolor, przesuwanie na spód lub wierzch; zapisany DXF się przez to nie zmienia
- **Ukrycie warstwy**, np. jednego kabla, ukrywa też punkty, które na nim leżą
- **Szukanie** (Ctrl+F) tekstów na rysunku i numerów punktów
- **Poligony → linie** na nowej warstwie; wspólne boki powstają raz, a łuki pozostają łukami
- **Punkty** na załamaniach (W), w dowolnym miejscu na linii (L) albo zupełnie dowolnie, a także wczytywane z TXT/CSV, zapisywane na wybranej warstwie
- **Punkty do tyczenia**: wszystkie załamania i równy podział długich odcinków, np. co najwyżej co 40 m
- **Powrót do pracy**: punkty z DXF zapisanego w GeoSzkic po otwarciu znowu można edytować, z numerami na swoich miejscach
- **Numery punktów**, które omijają linie, opisy, punkty i siebie nawzajem, i które można przeciągać; numer ustawiony dalej stoi na kresce połączonej z punktem. Znak punktu (kółko, kropka lub krzyżyk), jego wielkość i kolor są do wyboru
- **Znak punktu** można przesunąć tylko na szkicu, np. ze środka dużego symbolu; wykaz i DXF zachowują prawdziwe współrzędne
- **Numeracja w wybranej kolejności** (N): klikaj punkty po kolei albo całą linię, a wykaz w tabeli ułoży się tak samo
- **Długość zaznaczonej linii** od początku do końca, także złożonej z kilku kawałków na jednej warstwie, albo suma odcinków między klikniętymi punktami A, B, C…; w metrach ze współrzędnych pliku
- **Teksty**: własne można wstawiać, przesuwać i obracać; teksty z rysunku też można przesunąć, obrócić, powiększyć, zmienić lub usunąć oraz pokazać większe albo mniejsze
- **Opisy**: kopiowanie, tekst na odnośniku i własna biblioteka gotowych opisów
- **Arkusze** ustawiane ręcznie na rysunku, dowolna liczba drukowana razem w wybranej kolejności; na dole można zostawić puste miejsce na tabelkę
- **Projekty** (`.geoszkic`): punkty, numery, teksty, arkusze i widok zapisują się bez ruszania DXF; rysunek można podmienić na nowszy, a program wskaże, co przestało pasować
- **Kilka rysunków**: można dołączyć drugi DXF, także z innego układu, i zapisać je razem
- **Wydruk i PDF** od A4 do A0 w dowolnej skali, z opcjonalną ramką, tabelką, wykazem współrzędnych na arkuszu lub osobnej stronie , numerami stron od wybranego numeru i strzałką północy
- **Układy współrzędnych**: PL-2000 strefy 5–8 i PL-1992, rozpoznawane automatycznie
- **Górny pasek** podzielony na podpisane grupy: Projekt, Edycja, Widok, Rysunek, Punkty i Drukowanie
- **Ostatnio otwierane** rysunki i projekty na ekranie startowym i w menu Plik; układ okna i format papieru są pamiętane
- **Cofanie i ponawianie** (200 kroków) oraz kopia robocza na wypadek awarii

## Szybki start

### Windows

Uruchom `GeoSzkic-Setup.exe`. Program instaluje się dla bieżącego użytkownika, bez uprawnień administratora, i pojawia się w „Otwórz za pomocą” dla plików `.dxf`. Instalator nie jest podpisany, więc Windows może pokazać ostrzeżenie: wybierz **Więcej informacji → Uruchom mimo to**. Najnowszą wersję opiekunowie projektu znajdą na [stronie Actions](https://github.com/kuba-guider/GeoSzkic/actions/workflows/windows.yml), jako artefakt `GeoSzkic-Setup`.

### macOS

```bash
brew install qtbase proj cmake ninja
```

```bash
./packaging/build-mac.sh
```

```bash
open dist/GeoSzkic.app
```

Na próbę otwórz `examples/przylacze_energetyczne.dxf` i wczytaj `examples/punkty_pomiar.txt`: to zmyślone przyłącze energetyczne z 20 punktami pomiaru w PL-2000, strefa 6.

## Architektura

```mermaid
flowchart LR
  DXF[Plik DXF] --> R[DxfReader]
  R --> D[Drawing]
  TXT[TXT / CSV] --> P[PointsIO]
  D --> S[Session]
  P --> S
  S --> L[Labels]
  S --> V[Render]
  L --> V
  V --> M[MapView]
  V --> PR[PrintDialog]
  S --> W[DxfWriter]
  L --> W
  W --> OUT[Nowy plik DXF]
```

Kod jest podzielony na dwie biblioteki statyczne, dzięki czemu rdzeń można testować bez okna.

**`geocore`** (`src/core`, tylko typy z Qt Core i Gui)

| Plik | Za co odpowiada |
|---|---|
| `Drawing.h` | Model danych: warstwy, obiekty, wstawienia bloków, punkty, odcinki |
| `DxfReader` | Podział na tokeny i odczyt tekstowego DXF |
| `DxfWriter` | Dopisywanie do oryginalnych bajtów i usuwanie z nich |
| `Crs` | Rozpoznawanie i przeliczanie układów |
| `PointsIO` | Odczyt plików z punktami, zgadywanie układu i kolejności kolumn |
| `Measure` | Długości całych linii i najkrótsza droga po liniach od A do B |
| `Tools` | Poligony na linie, zbieranie załamań, numeracja punktów |

**`geoui`** (`src/ui`)

| Plik | Za co odpowiada |
|---|---|
| `Session` | Stan dokumentu, cofanie, widoczność, dane kopii roboczej |
| `Labels` | Bezkolizyjne rozmieszczanie numerów punktów |
| `Render` | Rysowanie wspólne dla ekranu, podglądu wydruku i drukarki |
| `MapView` | Przesuwanie, zoom, przyciąganie, zaznaczanie, przeciąganie numerów |
| `PrintDialog` | Geometria arkusza, podgląd i wydruk |
| `PointModel`, `MainWindow` | Tabela punktów, panele, menu, operacje na plikach |

`Session::apply()` to jedyne wejście dla zmian, które można cofnąć. Zapisuje migawkę punktów, dodanych linii i usuniętych warstw. Dzięki współdzieleniu danych w Qt (implicit sharing) migawki zajmują mało pamięci.

## Jak to działa

### Odczyt DXF

Plik jest dzielony na pary kod/wartość z zapamiętaną pozycją w bajtach. Od wersji AC1021 (AutoCAD 2007) tekst jest czytany jako UTF-8. Starsze pliki korzystają z `$DWGCODEPAGE`: domyślnie Windows-1250, a każda inna strona kodowa jest czytana jako Latin-1.

| Obsługa | Obiekty |
|---|---|
| Rysowane | `LINE`, `LWPOLYLINE`, `POLYLINE`, `CIRCLE`, `ARC`, `ELLIPSE`, `SPLINE`, `POINT`, `TEXT`, `MTEXT`, `ATTRIB`, `SOLID`, `TRACE`, `3DFACE`, `INSERT`, `DIMENSION`, `LEADER`, `HATCH` (jasne wypełnienie i obrys, bez wzoru) |
| Zliczane i zgłaszane, ale nierysowane | wszystkie pozostałe, np. `MULTILEADER`, oraz siatki zapisane jako polilinie |
| Pomijane | przestrzeń papieru, obiekty niewidoczne, `ATTDEF`, `VIEWPORT` |

Zagnieżdżone bloki są rozwijane do 16 poziomów, razem z szykami, nierówną skalą i odbitym układem obiektu (`230 = -1`). Inne kierunki wyciągnięcia (extrusion) nie są uwzględniane. Limit to 3 miliony obiektów na rysunek.

### Zapis DXF

Program nigdy nie generuje rysunku od nowa. Pracuje na oryginalnych bajtach i tylko:

1. wstawia nowe rekordy `LAYER` przed końcem tabeli warstw,
2. wstawia nowe obiekty przed końcem sekcji `ENTITIES`,
3. aktualizuje `$HANDSEED`,
4. wycina obiekty i rekordy warstw przy usuwaniu warstwy lub eksporcie pojedynczej.

Bez zmian wynik jest identyczny z oryginałem co do bajtu. Od wersji R13 nowe obiekty dostają unikalne uchwyty, znaczniki podklas i właściciela (przestrzeń modelu). Rekord warstwy znika tylko wtedy, gdy nic w pliku nie odwołuje się już do niej przez nazwę ani uchwyt. Numery punktów są zapisywane jako `TEXT` wpasowany w stałą szerokość (`72 = 5`), żeby inna czcionka w CAD nie wepchnęła ich na linię.

Zapis odbywa się przez `QSaveFile`, więc przerwany zapis nie zostawia niepełnego pliku. Program nie pozwala nadpisać rysunku źródłowego.

### Układy współrzędnych

| Układ | EPSG | Południk osiowy | Skala | Przesunięcie na wschód | Przesunięcie na północ |
|---|---|---|---|---|---|
| PL-2000 strefa 5 | 2176 | 15° | 0,999923 | 5 500 000 | 0 |
| PL-2000 strefa 6 | 2177 | 18° | 0,999923 | 6 500 000 | 0 |
| PL-2000 strefa 7 | 2178 | 21° | 0,999923 | 7 500 000 | 0 |
| PL-2000 strefa 8 | 2179 | 24° | 0,999923 | 8 500 000 | 0 |
| PL-1992 | 2180 | 19° | 0,9993 | 500 000 | −5 300 000 |

Wszystkie używają elipsoidy GRS80. Odwzorowania są zdefiniowane w kodzie, więc plik `proj.db` nie jest potrzebny. Układ jest zgadywany na podstawie mediany położenia obiektów, a zamienione osie są rozpoznawane.

**Osie:** interfejs i pliki tekstowe trzymają się konwencji geodezyjnej, w której X to północ, a Y to wschód. W DXF CAD X to wschód. W kodzie `QPointF.x()` w układzie ekranu („world”) to zawsze wschód.

### Pliki z punktami

Jeden punkt w wierszu: `nr X Y [H]`, rozdzielone spacjami, tabulatorami, średnikami lub przecinkami. Dozwolone są przecinki dziesiętne, wiersz nagłówka, komentarze od `#` lub `//` oraz kod przed współrzędnymi. Kodowanie to UTF-8, a w razie błędu Windows-1250. Program proponuje układ i kolejność kolumn, przy których punkty leżą najbliżej rysunku, i pozwala je zmienić.

### Rozmieszczanie numerów

Wysokość numerów podaje się w milimetrach na papierze, więc ułożenie zależy od skali szkicu, wspólnej dla głównego okna i okna wydruku.

1. Widoczne linie, opisy i znaczniki punktów trafiają jako przeszkody do regularnej siatki.
2. Najpierw układane są numery przesunięte ręcznie, jak najbliżej miejsca upuszczenia.
3. Pozostałe są próbowane na coraz większych okręgach wokół punktu, zaczynając od prawego górnego rogu.
4. Numer odsunięty dalej dostaje kreskę łączącą, która może przeciąć rysunek, ale nie inny numer.

Odstęp wynosi 0,18 wysokości numeru, ale co najmniej 0,3 mm na papierze. Algorytm jest zachłanny, nie szuka najlepszego ułożenia całości, i ma limit 60 milionów porównań, żeby gęsty rysunek w małej skali nie zawiesił programu. Numer bez wolnego miejsca trafia w najbliższe miejsce bez innych numerów i tekstów, nawet na linię, a program podaje, ile takich jest.

### Tolerancje

| Przypadek | Wartość |
|---|---|
| Punkt leżący na linii (ukrywanie warstw, numeracja wzdłuż linii) | 20 mm |
| Ten sam wierzchołek przy dodawaniu punktów i łączeniu boków | 1 mm |
| To samo położenie przy imporcie istniejącego numeru | 10 mm |
| Domknięcie polilinii powtórzonym ostatnim wierzchołkiem | 0,5 mm |

## Rozwijanie programu

### Budowanie i testy

```bash
cmake -S . -B build -G Ninja
```

```bash
cmake --build build
```

```bash
ctest --test-dir build --output-on-failure
```

`core_test` sprawdza odczyt, zapis, układy współrzędnych i pliki z punktami. `ui_test` steruje prawdziwym oknem poza ekranem, symulując mysz i klawiaturę, i niezależnie sprawdza, że żaden numer nie dotyka linii.

| Zmienna dla `ui_test` | Działanie |
|---|---|
| `SHOTS=<istniejący katalog>` | Zapisuje zrzuty ekranu, PDF-y i pliki DXF do obejrzenia |
| `BIG=<plik.dxf>` | Uruchamia pomiar czasu na dużym rysunku (bez niej test jest pomijany) |

Do szukania błędów pamięci służy wersja z AddressSanitizer i UBSan:

```bash
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGEOSZKIC_SANITIZE=ON
```

`roundtrip wejscie.dxf wyjscie.dxf` zamienia wszystkie poligony na linie, dodaje każde załamanie jako punkt i zapisuje wynik. Przydaje się do sprawdzania plików inną biblioteką DXF.

### Pakowanie na Windows

`packaging/build-windows.ps1` buduje program kompilatorem MSVC, uruchamia testy i tworzy `dist\GeoSzkic-Setup.exe` w Inno Setup. Potrzebuje Visual Studio 2022 z C++, Qt 6 dla MSVC w `PATH`, vcpkg i Inno Setup 6. PROJ pochodzi z vcpkg, bez obsługi sieci i TIFF.

Workflow `.github/workflows/windows.yml` na GitHubie uruchamia ten sam skrypt dla `main`, `windows-build` i pull requestów. Potem po cichu instaluje program, otwiera przykładowy rysunek, sprawdza, czy żadna biblioteka nie jest ładowana spoza folderu instalacji, i odinstalowuje go. Wypchnięcie tagu, np. `v0.1.0`, publikuje też instalator na stronie Releases.

### Pakowanie na macOS

`packaging/build-mac.sh [wynik.app]` buduje wersję release, dołącza Qt i PROJ przez `macdeployqt`, poprawia pozostałe ścieżki do bibliotek Homebrew i nadaje podpis ad hoc. Domyślny wynik to `dist/GeoSzkic.app`.

Po podniesieniu wersji uruchom `python3 packaging/icon/make_icon.py` na Macu, bo ikona zawiera numer wersji.

Program wymaga Maca z procesorem Apple i systemu nie starszego niż ten, dla którego zbudowano biblioteki Homebrew (obecnie macOS 26). Obsługa starszych systemów wymaga zbudowania z oficjalnymi pakietami Qt. Bez podpisu Apple Developer macOS ostrzega przy otwieraniu programu na innym Macu.

### Dodawanie narzędzia

1. Logikę umieść w `src/core/Tools`, bez kodu okien, i przetestuj w `core_test`.
2. Dodaj do `MainWindow` operację, która zwraca opis błędu albo pusty tekst, gdy się udało.
3. Zmieniaj dokument przez `Session::apply()`, żeby działały cofanie i kopia robocza.
4. Dodaj przycisk w `MainWindow::buildToolbar`.

Komentarze w kodzie są po angielsku, a teksty interfejsu po polsku.

### Kopie robocze

Niezapisana praca trafia sekundę po każdej zmianie dokumentu do `~/Library/Application Support/GeoSzkic/GeoSzkic/kopia-<pid>.json` (w Windows `%APPDATA%\GeoSzkic\GeoSzkic`), a przy zwykłym zamknięciu plik jest usuwany. Plik blokady rozdziela kopie kilku uruchomionych programów.

## Ograniczenia

- Pliki DWG i binarne DXF nie są obsługiwane.
- Numery nie omijają obiektów, których program nie rysuje, np. kreskowań. W zapisanym pliku te obiekty zostają.
- Poligony wewnątrz bloków nie są zamieniane na linie.
- Usunięcie warstwy usuwa też wstawione na niej bloki. Eksport warstwy pomija jej obiekty należące do bloków z innych warstw.
- Zapisane pliki były sprawdzane ręcznie biblioteką [ezdxf](https://ezdxf.mozman.at/) (nie jest to część testów), ale nie były weryfikowane w AutoCAD-zie.
