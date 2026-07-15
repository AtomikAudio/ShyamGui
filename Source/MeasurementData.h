#pragma once
#include <JuceHeader.h>
#include "AcousticEngine.h"
#include <vector>
#include <algorithm>
#include <cmath>

#ifndef M_PI
 #define M_PI 3.14159265358979323846
#endif

// ---------------------------------------------------------------------------
// MeasurementData - loads real horizontal polar readings from
// MeasurementIntegrationPack (CSV) with .xlsx fallback, and converts them
// into on-axis-normalised linear gain:
//     R = 10^((SPL - SPL_onAxis)/20)
// Header-only (inline) so it can be included by more than one translation
// unit without an ODR violation.
// ---------------------------------------------------------------------------

struct MeasuredCurve
{
    std::vector<float> angleDeg;   // sorted ascending [0, 360)
    std::vector<float> splAbs;     // absolute dB from the reading file
    std::vector<float> R;          // linear gain, on-axis normalised (engine)
    float onAxisR   = 0.0f;        // = 1 when ok
    float onAxisSpl = 0.0f;        // absolute dB at on-axis
    float peakSpl   = 0.0f;        // absolute dB at peak
    float beamwidthDeg = 0.0f;     // full -6 dB beamwidth (deg), 0 if unknown
    bool  trustForModel = true;    // false for room-mode / corrupt sweeps
    juce::String sourceFile;       // CSV or xlsx name (traceability)
    bool  ok = false;
};

struct MeasuredFreq
{
    int           hz = 0;
    MeasuredCurve d05;             // 0.5 m
    MeasuredCurve d1;              // 1.0 m
    MeasuredCurve d2;              // 2.0 m (Room / ShyamGuild only)
    float         rMax = 1.0f;     // ceil(max R over curves) for ring scaling
    float         beamwidthDeg = 0.0f;
    bool          trustForModel = true;
    juce::String  sourceFile;
    bool          ok = false;
};

struct MeasuredSet
{
    std::vector<MeasuredFreq> freqs;
    bool ok = false;
    int          source = 0;          // OpenField / Gylt
    juce::String sourceName;          // "Ground Plane" / "Room"
    juce::String packPath;            // MeasurementIntegrationPack/Data if used
};

namespace MeasurementData
{
    // Raw degree / dB-SPL pair list parsed from one sheet.
    struct RawSweep
    {
        std::vector<float> deg;
        std::vector<float> spl;
        bool ok = false;
    };

    inline int columnIndexFromCellRef (const juce::String& cellRef)
    {
        // "B12" -> column 'B'. Returns 0 for A, 1 for B, -1 if none.
        if (cellRef.isEmpty()) return -1;
        const juce::juce_wchar c = juce::CharacterFunctions::toUpperCase (cellRef[0]);
        if (c < 'A' || c > 'Z') return -1;
        return (int) (c - 'A');
    }

    inline RawSweep parseSheetXml (const juce::String& xml)
    {
        RawSweep out;
        std::unique_ptr<juce::XmlElement> root (juce::XmlDocument::parse (xml));
        if (root == nullptr) return out;

        juce::XmlElement* sheetData = root->getChildByName ("sheetData");
        if (sheetData == nullptr) return out;

        for (auto* row = sheetData->getChildByName ("row"); row != nullptr;
             row = row->getNextElementWithTagName ("row"))
        {
            const int rowIndex = row->getIntAttribute ("r", -1);
            if (rowIndex == 1) continue;   // header row (Degree / dBSPL)

            float a = std::numeric_limits<float>::quiet_NaN();
            float b = std::numeric_limits<float>::quiet_NaN();

            for (auto* c = row->getChildByName ("c"); c != nullptr;
                 c = c->getNextElementWithTagName ("c"))
            {
                // Skip shared-string cells (text); we only want numeric values.
                if (c->getStringAttribute ("t") == "s") continue;

                auto* v = c->getChildByName ("v");
                if (v == nullptr) continue;

                const int col = columnIndexFromCellRef (c->getStringAttribute ("r"));
                const float val = (float) v->getAllSubText().getDoubleValue();
                if      (col == 0) a = val;
                else if (col == 1) b = val;
            }

            if (! std::isnan (a) && ! std::isnan (b))
            {
                out.deg.push_back (a);
                out.spl.push_back (b);
            }
        }

        out.ok = ! out.deg.empty();
        return out;
    }

    inline RawSweep loadXlsxSweep (const juce::File& file)
    {
        RawSweep out;
        if (! file.existsAsFile()) return out;

        juce::ZipFile zip (file);
        const int idx = zip.getIndexOfFileName ("xl/worksheets/sheet1.xml");
        if (idx < 0) return out;

        std::unique_ptr<juce::InputStream> in (zip.createStreamForEntry (idx));
        if (in == nullptr) return out;

        const juce::String xml = in->readEntireStreamAsString();
        return parseSheetXml (xml);
    }

    inline float energyAverageDB (const std::vector<float>& a, const std::vector<float>& b)
    {
        double acc = 0.0; size_t n = 0;
        for (float v : a) { acc += std::pow (10.0, v / 10.0); ++n; }
        for (float v : b) { acc += std::pow (10.0, v / 10.0); ++n; }
        if (n == 0) return 0.0f;
        return (float) (10.0 * std::log10 (acc / (double) n));
    }

    // SPL nearest the on-axis (0 deg) sample in a raw sweep, or NaN if empty.
    inline float onAxisSPL (const RawSweep& s)
    {
        float best = std::numeric_limits<float>::quiet_NaN();
        float bestAbs = 1.0e9f;
        for (size_t i = 0; i < s.deg.size(); ++i)
        {
            float wrapped = std::fmod (s.deg[i] + 180.0f, 360.0f) - 180.0f; // -> [-180,180)
            if (std::abs (wrapped) < bestAbs) { bestAbs = std::abs (wrapped); best = s.spl[i]; }
        }
        return best;
    }

    // Build one curve from one sweep only — never shares a reference with
    // another distance (that was mixing 0.5 m and 1 m levels).
    inline MeasuredCurve buildCurve (const RawSweep& sweep)
    {
        MeasuredCurve c;
        if (! sweep.ok) return c;

        std::vector<size_t> order (sweep.deg.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort (order.begin(), order.end(),
                   [&] (size_t l, size_t r) { return sweep.deg[l] < sweep.deg[r]; });

        bool hasZero = false;
        for (size_t k : order)
        {
            float d = sweep.deg[k];
            while (d < 0.0f)    d += 360.0f;
            while (d >= 360.0f) d -= 360.0f;
            if (d < 0.5f || d > 359.5f) hasZero = true;
        }

        c.angleDeg.reserve (order.size());
        c.splAbs.reserve (order.size());
        c.R.reserve (order.size());

        float bestAbs = 1.0e9f;
        float onAxisSpl = 0.0f;
        float peakSpl = -1.0e9f;

        for (size_t k : order)
        {
            float d = sweep.deg[k];
            while (d < 0.0f)    d += 360.0f;
            while (d >= 360.0f) d -= 360.0f;
            if (hasZero && d > 359.5f) continue;   // drop bad 360 deg seam

            const float spl = sweep.spl[k];
            c.angleDeg.push_back (d);
            c.splAbs.push_back (spl);
            peakSpl = std::max (peakSpl, spl);

            float wrapped = std::fmod (d + 180.0f, 360.0f) - 180.0f;
            if (std::abs (wrapped) < bestAbs) { bestAbs = std::abs (wrapped); onAxisSpl = spl; }
        }

        if (c.angleDeg.size() < 2) return c;

        c.onAxisSpl = onAxisSpl;
        c.peakSpl   = peakSpl;
        // Engine: on-axis gain = 1 (each curve uses its own on-axis level).
        for (float spl : c.splAbs)
            c.R.push_back ((float) std::pow (10.0, (spl - onAxisSpl) / 20.0));
        c.onAxisR = 1.0f;
        c.ok = true;
        return c;
    }

    // Full -6 dB beamwidth from on-axis (walk both sides until rel < -6 dB).
    inline float computeBeamwidthDeg (const MeasuredCurve& c)
    {
        if (! c.ok || c.angleDeg.size() < 2) return 0.0f;

        auto relInterp = [&] (float deg) -> float
        {
            while (deg < 0.0f)    deg += 360.0f;
            while (deg >= 360.0f) deg -= 360.0f;
            const auto& A = c.angleDeg;
            const auto& S = c.splAbs;
            if (deg <= A.front() || deg >= A.back())
            {
                const float a0 = A.back(), a1 = A.front() + 360.0f;
                const float d  = deg < A.front() ? deg + 360.0f : deg;
                const float t  = (d - a0) / std::max (1.0e-6f, a1 - a0);
                return (S.back() + t * (S.front() - S.back())) - c.onAxisSpl;
            }
            for (size_t i = 1; i < A.size(); ++i)
                if (deg <= A[i])
                {
                    const float t = (deg - A[i - 1]) / std::max (1.0e-6f, A[i] - A[i - 1]);
                    return (S[i - 1] + t * (S[i] - S[i - 1])) - c.onAxisSpl;
                }
            return S.back() - c.onAxisSpl;
        };

        float left = 0.0f, right = 0.0f;
        for (float a = 0.0f; a <= 180.0f; a += 0.5f)
            if (relInterp (a) < -6.0f) { left = a; break; }
            else left = a;
        for (float a = 0.0f; a <= 180.0f; a += 0.5f)
            if (relInterp (360.0f - a) < -6.0f) { right = a; break; }
            else right = a;
        return left + right;
    }

    inline void finalizeCurve (MeasuredCurve& c, bool trust, const juce::String& sourceFile)
    {
        if (! c.ok) return;
        c.trustForModel = trust;
        c.sourceFile    = sourceFile;
        c.beamwidthDeg  = computeBeamwidthDeg (c);
    }

    inline juce::File fileFor (const juce::File& folder, int hz, const juce::String& dist)
    {
        return folder.getChildFile ("Frequency_" + juce::String (hz) + "_"
                                    + dist + "Horizantal.xlsx");
    }

    // CLIO 2D Directivity Analysis PNG (Room readings).
    //
    // WHY spikes happened before:
    //  1) The vertical axis (0 deg / 180 deg) is solid black from dB *labels*,
    //     not the curve — ray-casting there produced wild radii.
    //  2) Grid ticks and the outer frame were sometimes picked as the curve.
    //  3) Connecting those bad samples made "peak / starburst" plots.
    //
    // Fix: ignore the label axis, accept only a thin black stroke with white
    // just outside it, interpolate gaps, then median-filter + smooth.
    namespace detail
    {
        inline bool isDark (const juce::Image& img, int x, int y)
        {
            if (x < 0 || y < 0 || x >= img.getWidth() || y >= img.getHeight()) return false;
            return img.getPixelAt (x, y).getBrightness() < 0.16f;   // pure black stroke
        }

        inline bool isWhite (const juce::Image& img, int x, int y)
        {
            if (x < 0 || y < 0 || x >= img.getWidth() || y >= img.getHeight()) return false;
            return img.getPixelAt (x, y).getBrightness() > 0.82f;
        }

        // Vertical label axis is unusable (dB numbers are solid black).
        inline bool isLabelAxis (int deg)
        {
            const int d = ((deg % 360) + 360) % 360;
            return d <= 12 || d >= 348 || (d >= 168 && d <= 192);
        }

        // Outermost thin curve stroke along one ray, or -1 if none.
        inline int curveRadiusAt (const juce::Image& img, float cx, float cy, float deg)
        {
            const float rad  = (deg - 90.0f) * (float) M_PI / 180.0f;
            const float cosA = std::cos (rad);
            const float sinA = std::sin (rad);

            int best = -1;
            bool inB = false;
            int s = 0;
            // Curve lives between ~-12 dB and +6 dB rings on CLIO plots.
            for (int r = 170; r <= 255; ++r)
            {
                const int x = (int) std::lround (cx + (float) r * cosA);
                const int y = (int) std::lround (cy + (float) r * sinA);
                const bool b = isDark (img, x, y);
                if (b && ! inB) { s = r; inB = true; }
                if (! b && inB)
                {
                    const int span = r - s;
                    // Curve stroke is 2–5 px; long runs are labels/artifacts.
                    if (span >= 2 && span <= 5)
                    {
                        const int xo = (int) std::lround (cx + (float) (r + 4) * cosA);
                        const int yo = (int) std::lround (cy + (float) (r + 4) * sinA);
                        if (isWhite (img, xo, yo))
                            best = (s + r - 1) / 2;
                    }
                    inB = false;
                }
            }
            return best;
        }

        inline float clioRadiusToDb (float r)
        {
            constexpr float rMin = 58.0f, rMax = 278.0f;
            return -24.0f + (r - rMin) * 30.0f / (rMax - rMin);
        }

        inline void medianFilterCircular (std::vector<float>& a, int halfWin)
        {
            const int n = (int) a.size();
            if (n == 0) return;
            std::vector<float> out (a.size());
            std::vector<float> win;
            win.reserve ((size_t) halfWin * 2 + 1);
            for (int i = 0; i < n; ++i)
            {
                win.clear();
                for (int k = -halfWin; k <= halfWin; ++k)
                    win.push_back (a[(size_t) ((i + k + n * 8) % n)]);
                std::nth_element (win.begin(), win.begin() + (int) win.size() / 2, win.end());
                out[(size_t) i] = win[win.size() / 2];
            }
            a.swap (out);
        }

        inline void smoothCircular (std::vector<float>& a, int halfWin)
        {
            const int n = (int) a.size();
            if (n == 0) return;
            std::vector<float> out (a.size());
            const float inv = 1.0f / (float) (2 * halfWin + 1);
            for (int i = 0; i < n; ++i)
            {
                float s = 0.0f;
                for (int k = -halfWin; k <= halfWin; ++k)
                    s += a[(size_t) ((i + k + n * 8) % n)];
                out[(size_t) i] = s * inv;
            }
            a.swap (out);
        }
    }

    // Two distinct measurement environments for the same subwoofer. They are
    // kept fully separate (never merged); the UI picks which one is active.
    // Room (Gylt) maps to ShyamGuild CSVs; Ground Plane maps to Factory CSVs.
    enum Source { OpenField = 0, Gylt = 1 };   // Ground Plane / Room (display names)

    inline const char* packSetName (int source)
    {
        return source == Gylt ? "ShyamGuild" : "Factory";
    }

    // Quality flags from MeasurementIntegrationPack/specs/QUALITY_AND_DEFAULTS.md
    inline bool isTrustedForModel (int source, int hz, float distanceM = 0.5f)
    {
        if (hz == 30) return false;                         // room modes / corrupt
        if (distanceM > 1.5f) return false;                 // 2.0 m reverberant
        if (source == Gylt)
            return hz == 80 || hz == 200 || hz == 500;
        // Factory: skip 30 Hz; trust 60/100/150/200
        return hz == 60 || hz == 100 || hz == 150 || hz == 200;
    }

    inline juce::String csvFileName (const juce::String& setName, int hz, float distanceM)
    {
        juce::String distTag = "1p0";
        if (std::abs (distanceM - 0.5f) < 1.0e-3f)      distTag = "0p5";
        else if (std::abs (distanceM - 2.0f) < 1.0e-3f) distTag = "2p0";
        return setName + "_" + juce::String (hz) + "Hz_" + distTag + "m.csv";
    }

    inline RawSweep loadCsvSweep (const juce::File& file)
    {
        RawSweep out;
        if (! file.existsAsFile()) return out;

        juce::StringArray lines;
        file.readLines (lines);
        for (int i = 0; i < lines.size(); ++i)
        {
            auto line = lines[i].trim();
            if (line.isEmpty() || line.startsWithIgnoreCase ("degree"))
                continue;
            auto tokens = juce::StringArray::fromTokens (line, ",", "\"");
            if (tokens.size() < 2) continue;
            out.deg.push_back (tokens[0].getFloatValue());
            out.spl.push_back (tokens[1].getFloatValue());
        }
        out.ok = out.deg.size() >= 2;
        return out;
    }

    // Prefer MeasurementIntegrationPack CSV; fall back to legacy .xlsx.
    inline MeasuredCurve loadCurvePreferPack (const juce::File& packDir,
                                              const juce::File& xlsxFolder,
                                              int source, int hz, float distanceM)
    {
        MeasuredCurve c;
        const juce::String setName = packSetName (source);
        const juce::String csvName = csvFileName (setName, hz, distanceM);
        const juce::File csv = packDir.getChildFile (csvName);

        juce::String srcName;
        if (csv.existsAsFile())
        {
            c = buildCurve (loadCsvSweep (csv));
            srcName = csvName;
        }
        else
        {
            const juce::String dist = (std::abs (distanceM - 0.5f) < 1.0e-3f) ? "0.5"
                                    : (std::abs (distanceM - 2.0f) < 1.0e-3f) ? "2" : "1";
            const juce::File xlsx = fileFor (xlsxFolder, hz, dist);
            c = buildCurve (loadXlsxSweep (xlsx));
            srcName = xlsx.getFileName();
        }

        finalizeCurve (c, isTrustedForModel (source, hz, distanceM), srcName);
        return c;
    }

    inline int parseHzFromName (const juce::String& name)
    {
        for (int i = 0; i < name.length(); ++i)
        {
            juce::String digits;
            while (i < name.length() && juce::CharacterFunctions::isDigit (name[i]))
                digits += name[i++];
            if (digits.isNotEmpty() && i < name.length()
                && name.substring (i).startsWithIgnoreCase ("Hz"))
                return digits.getIntValue();
        }
        return -1;
    }

    inline juce::File pngFileFor (const juce::File& folder, int hz)
    {
        // "XN 18 SUB Horizontal 40Hzs.png" (note occasional double-space before 30).
        // Match exact Hz (avoid "30Hz" matching inside "130Hz").
        auto matches = folder.findChildFiles (juce::File::findFiles, false, "*.png");
        for (const auto& f : matches)
            if (parseHzFromName (f.getFileName()) == hz)
                return f;
        return {};
    }

    // Room = ShyamGuild (pack CSV / shyamGuildMeasurements). Ground Plane = Factory.
    // Plots are drawn live from these readings — never from pasted PNGs.
    inline std::vector<int> discoverFrequencies (const juce::File& packDir,
                                                 const juce::File& xlsxFolder,
                                                 int source)
    {
        std::vector<int> out;
        const int roomFreqs[] = { 30, 80, 200, 500 };
        const int gpFreqs[]   = { 30, 60, 100, 150, 200 };
        const int* list = (source == Gylt) ? roomFreqs : gpFreqs;
        const int  n    = (source == Gylt) ? 4 : 5;
        const juce::String setName = packSetName (source);
        for (int i = 0; i < n; ++i)
        {
            const int hz = list[i];
            const bool hasCsv = packDir.getChildFile (csvFileName (setName, hz, 0.5f)).existsAsFile()
                             || packDir.getChildFile (csvFileName (setName, hz, 1.0f)).existsAsFile()
                             || packDir.getChildFile (csvFileName (setName, hz, 2.0f)).existsAsFile();
            const bool hasXlsx = fileFor (xlsxFolder, hz, "1").existsAsFile()
                              || fileFor (xlsxFolder, hz, "0.5").existsAsFile()
                              || fileFor (xlsxFolder, hz, "2").existsAsFile();
            if (hasCsv || hasXlsx)
                out.push_back (hz);
        }
        return out;
    }

    inline RawSweep loadClioPolarPng (const juce::File& file)
    {
        RawSweep out;
        if (! file.existsAsFile()) return out;

        juce::Image img = juce::ImageFileFormat::loadFrom (file);
        if (! img.isValid()) return out;

        constexpr float cx = 512.0f, cy = 395.0f;
        std::vector<float> radius (360, -1.0f);

        for (int deg = 0; deg < 360; ++deg)
        {
            if (detail::isLabelAxis (deg)) continue;   // dB labels, not the curve
            const int r = detail::curveRadiusAt (img, cx, cy, (float) deg);
            if (r > 0) radius[(size_t) deg] = (float) r;
        }

        // Fill gaps (label axis + missed samples) by circular linear interp.
        for (int i = 0; i < 360; ++i)
        {
            if (radius[(size_t) i] > 0.0f) continue;
            int prev = -1, next = -1;
            for (int k = 1; k < 180; ++k)
                if (radius[(size_t) ((i - k + 360) % 360)] > 0.0f) { prev = (i - k + 360) % 360; break; }
            for (int k = 1; k < 180; ++k)
                if (radius[(size_t) ((i + k) % 360)] > 0.0f) { next = (i + k) % 360; break; }
            if (prev >= 0 && next >= 0)
            {
                const int d0 = (i - prev + 360) % 360;
                const int d1 = (next - i + 360) % 360;
                const float t = (float) d0 / (float) juce::jmax (1, d0 + d1);
                radius[(size_t) i] = radius[(size_t) prev] * (1.0f - t)
                                   + radius[(size_t) next] * t;
            }
            else if (prev >= 0) radius[(size_t) i] = radius[(size_t) prev];
            else if (next >= 0) radius[(size_t) i] = radius[(size_t) next];
        }

        int valid = 0;
        for (float r : radius) if (r > 0.0f) ++valid;
        if (valid < 90) return out;

        detail::medianFilterCircular (radius, 4);
        detail::smoothCircular (radius, 5);

        // Relative dB with peak = 0 (CLIO convention).
        std::vector<float> db (360);
        float peak = -1.0e9f;
        for (int i = 0; i < 360; ++i)
        {
            db[(size_t) i] = detail::clioRadiusToDb (radius[(size_t) i]);
            peak = std::max (peak, db[(size_t) i]);
        }

        out.deg.reserve (360);
        out.spl.reserve (360);
        for (int i = 0; i < 360; ++i)
        {
            out.deg.push_back ((float) i);
            out.spl.push_back (db[(size_t) i] - peak);   // peak -> 0 dB
        }
        out.ok = true;
        return out;
    }

    inline const char* sourceName (int source)
    {
        return source == Gylt ? "Room" : "Ground Plane";
    }

    // Resolve a dataset folder portably (Windows/macOS).
    // Walks up from CWD and the executable (including .app/Contents/MacOS)
    // looking for any of the relative candidates. Optional markerFile must exist
    // inside a candidate (e.g. "manifest.csv") before it is accepted.
    inline juce::File resolveSourceFolder (const juce::File& legacyDevPath,
                                           const std::vector<juce::String>& rels,
                                           const juce::String& markerFile = {})
    {
        auto accept = [&] (const juce::File& cand) -> bool
        {
            if (! cand.isDirectory()) return false;
            return markerFile.isEmpty() || cand.getChildFile (markerFile).existsAsFile();
        };

        if (accept (legacyDevPath)) return legacyDevPath;

        auto searchFrom = [&] (juce::File root) -> juce::File
        {
            for (int depth = 0; depth < 14; ++depth)
            {
                for (const auto& rel : rels)
                {
                    const juce::File cand = root.getChildFile (rel);
                    if (accept (cand)) return cand;
                }

               #if JUCE_MAC
                // Xcode / packaged .app: also check sibling Resources
                const juce::File resources = root.getChildFile ("Resources");
                if (resources.isDirectory())
                {
                    for (const auto& rel : rels)
                    {
                        const juce::File cand = resources.getChildFile (rel);
                        if (accept (cand)) return cand;
                    }
                }
               #endif

                const juce::File parent = root.getParentDirectory();
                if (parent == root) break;
                root = parent;
            }
            return {};
        };

        if (auto f = searchFrom (juce::File::getCurrentWorkingDirectory()); f != juce::File())
            return f;

        const juce::File exeDir = juce::File::getSpecialLocation (
                                     juce::File::currentExecutableFile)
                                     .getParentDirectory();
        if (auto f = searchFrom (exeDir); f != juce::File())
            return f;

        return legacyDevPath;   // missing — caller handles !ok
    }

    // MeasurementIntegrationPack/Data — primary source of real CSV readings.
    inline juce::File packDataFolder()
    {
        return resolveSourceFolder (
            juce::File ("D:\\shayam gui\\prediction software\\MeasurementIntegrationPack\\Data"),
            { "prediction software/MeasurementIntegrationPack/Data",
              "MeasurementIntegrationPack/Data",
              "Data" },
            "manifest.csv");
    }

    // Legacy .xlsx folders (fallback when a pack CSV is missing).
    inline juce::File folderForSource (int source)
    {
        const juce::File pack = packDataFolder();
        if (pack.isDirectory() && pack.getChildFile ("manifest.csv").existsAsFile())
            return pack;

        // Room = real guild measurements (.xlsx).
        if (source == Gylt)
            return resolveSourceFolder (
                juce::File ("D:\\shayam gui\\shyamGuildMeasurements"),
                { "shyamGuildMeasurements" });

        // Ground Plane / open field = Factory Readings (.xlsx).
        return resolveSourceFolder (
            juce::File ("D:\\shayam gui\\Factory Readings\\Factory_1m\\Factory_1m"),
            { "Factory Readings/Factory_1m/Factory_1m" });
    }

    inline juce::File xlsxFolderForSource (int source)
    {
        if (source == Gylt)
            return resolveSourceFolder (
                juce::File ("D:\\shayam gui\\shyamGuildMeasurements"),
                { "shyamGuildMeasurements" });

        return resolveSourceFolder (
            juce::File ("D:\\shayam gui\\Factory Readings\\Factory_1m\\Factory_1m"),
            { "Factory Readings/Factory_1m/Factory_1m" });
    }

    // Backwards-compatible default (Open Field).
    inline juce::File resolveFolder() { return folderForSource (OpenField); }

    // Linear-interpolate R at an arbitrary degree from a (sorted) curve.
    // Handles full-circle wrap so 359° -> 0° is continuous.
    inline float interpCurve (const MeasuredCurve& cv, float deg)
    {
        const auto& A = cv.angleDeg;
        const auto& R = cv.R;
        if (A.empty()) return 0.0f;

        while (deg < 0.0f)    deg += 360.0f;
        while (deg >= 360.0f) deg -= 360.0f;

        if (A.size() == 1) return R.front();

        // Wrap segment between last and first sample.
        if (deg <= A.front() || deg >= A.back())
        {
            const float a0 = A.back(), a1 = A.front() + 360.0f;
            const float d  = deg < A.front() ? deg + 360.0f : deg;
            const float t  = (d - a0) / std::max (1.0e-6f, a1 - a0);
            return R.back() + t * (R.front() - R.back());
        }

        for (size_t i = 1; i < A.size(); ++i)
            if (deg <= A[i])
            {
                const float t = (deg - A[i - 1]) / std::max (1.0e-6f, A[i] - A[i - 1]);
                return R[i - 1] + t * (R[i] - R[i - 1]);
            }
        return R.back();
    }

    // Interpolate absolute SPL (dB) vs angle — CLIO-style (dB domain, not linear R).
    inline float interpSplDb (const MeasuredCurve& cv, float deg)
    {
        const auto& A = cv.angleDeg;
        const auto& S = cv.splAbs;
        if (A.empty() || S.size() != A.size()) return 0.0f;

        while (deg < 0.0f)    deg += 360.0f;
        while (deg >= 360.0f) deg -= 360.0f;

        if (A.size() == 1) return S.front();

        auto sampleAt = [&] (float a0, float s0, float a1, float s1, float d) -> float
        {
            const float span = std::max (1.0e-6f, a1 - a0);
            float t = (d - a0) / span;
            t = t * t * (3.0f - 2.0f * t);   // smoothstep between samples
            return s0 + t * (s1 - s0);
        };

        if (deg <= A.front() || deg >= A.back())
        {
            const float a0 = A.back(), a1 = A.front() + 360.0f;
            const float d  = deg < A.front() ? deg + 360.0f : deg;
            return sampleAt (a0, S.back(), a1, S.front(), d);
        }

        for (size_t i = 1; i < A.size(); ++i)
            if (deg <= A[i])
                return sampleAt (A[i - 1], S[i - 1], A[i], S[i], deg);
        return S.back();
    }

    // Exact measured points, on-axis normalised (CLIO): rel_dB = SPL - SPL(0°).
    // Never invents angles — plot/interpolate through these only.
    inline void measuredPointsDb (const MeasuredCurve& cv,
                                  std::vector<float>& degs, std::vector<float>& dbs)
    {
        degs.clear(); dbs.clear();
        if (! cv.ok || cv.splAbs.size() < 2) return;

        degs.reserve (cv.angleDeg.size());
        dbs.reserve (cv.splAbs.size());
        for (size_t i = 0; i < cv.angleDeg.size(); ++i)
        {
            degs.push_back (cv.angleDeg[i]);
            dbs.push_back (cv.splAbs[i] - cv.onAxisSpl);
        }
    }

    // Upsample one curve to 1 deg for engine / dense stroke fallback.
    // On-axis = 0 dB (CLIO convention). Single curve only — never merges distances.
    inline void sampleCurveDb (const MeasuredCurve& cv,
                               std::vector<float>& degs, std::vector<float>& dbs)
    {
        degs.clear(); dbs.clear();
        if (! cv.ok || cv.splAbs.size() < 2) return;

        degs.reserve (360);
        dbs.reserve (360);
        for (int deg = 0; deg < 360; ++deg)
        {
            const float spl = interpSplDb (cv, (float) deg);
            degs.push_back ((float) deg);
            dbs.push_back (spl - cv.onAxisSpl);
        }
    }

    // Curve at a requested measurement distance. Falls back to nearest
    // available distance (never blends distances).
    inline const MeasuredCurve* curveAtDistance (const MeasuredFreq& mf, float distanceM)
    {
        const MeasuredCurve* exact = nullptr;
        if (std::abs (distanceM - 0.5f) < 1.0e-3f)      exact = mf.d05.ok ? &mf.d05 : nullptr;
        else if (std::abs (distanceM - 2.0f) < 1.0e-3f) exact = mf.d2.ok  ? &mf.d2  : nullptr;
        else                                             exact = mf.d1.ok  ? &mf.d1  : nullptr;
        if (exact != nullptr) return exact;

        // Fallback order: prefer closer free-field distances.
        if (mf.d05.ok) return &mf.d05;
        if (mf.d1.ok)  return &mf.d1;
        if (mf.d2.ok)  return &mf.d2;
        return nullptr;
    }

    // Default primary: prefer 0.5 m, else 1 m, else 2 m.
    inline const MeasuredCurve* primaryCurve (const MeasuredFreq& mf)
    {
        return curveAtDistance (mf, 0.5f);
    }

    // Distances that have at least one loaded sweep in this set.
    inline std::vector<float> availableDistances (const MeasuredSet& set)
    {
        bool has05 = false, has1 = false, has2 = false;
        for (const auto& mf : set.freqs)
        {
            if (mf.d05.ok) has05 = true;
            if (mf.d1.ok)  has1  = true;
            if (mf.d2.ok)  has2  = true;
        }
        std::vector<float> out;
        if (has05) out.push_back (0.5f);
        if (has1)  out.push_back (1.0f);
        if (has2)  out.push_back (2.0f);
        return out;
    }

    // Directivity tables for the engine at the selected measurement distance.
    // One pattern per measured frequency so the SPL heat map updates with f.
    // On-axis gain = 1. Never merges distances or sets.
    inline std::vector<DirectivityPattern> buildDirectivityTables (const MeasuredSet& set,
                                                                   float distanceM = 0.5f)
    {
        std::vector<DirectivityPattern> out;
        for (const auto& mf : set.freqs)
        {
            const MeasuredCurve* cv = curveAtDistance (mf, distanceM);
            if (cv == nullptr || ! cv->ok || cv->angleDeg.size() < 2) continue;

            DirectivityPattern dp;
            dp.hz = mf.hz;
            dp.gain.assign (360, 1.0f);
            for (int deg = 0; deg < 360; ++deg)
            {
                const float spl = interpSplDb (*cv, (float) deg);
                const float g = (float) std::pow (10.0, (spl - cv->onAxisSpl) / 20.0);
                dp.gain[(size_t) deg] = juce::jlimit (0.0f, 2.0f, g);
            }
            dp.ok = true;
            out.push_back (std::move (dp));
        }
        return out;
    }

    inline MeasuredSet loadMeasurements (const juce::File& /*folder*/, int source = OpenField)
    {
        MeasuredSet set;
        set.source     = source;
        set.sourceName = sourceName (source);

        const juce::File packDir    = packDataFolder();
        const juce::File xlsxFolder = xlsxFolderForSource (source);
        set.packPath = packDir.isDirectory() ? packDir.getFullPathName() : juce::String();

        const auto freqList = discoverFrequencies (packDir, xlsxFolder, source);

        for (int hz : freqList)
        {
            MeasuredFreq mf;
            mf.hz = hz;

            // Each distance is built independently (no shared reference level).
            mf.d05 = loadCurvePreferPack (packDir, xlsxFolder, source, hz, 0.5f);
            mf.d1  = loadCurvePreferPack (packDir, xlsxFolder, source, hz, 1.0f);
            mf.d2  = loadCurvePreferPack (packDir, xlsxFolder, source, hz, 2.0f);
            mf.ok  = mf.d05.ok || mf.d1.ok || mf.d2.ok;

            if (const MeasuredCurve* p = primaryCurve (mf))
            {
                mf.beamwidthDeg  = p->beamwidthDeg;
                mf.trustForModel = p->trustForModel;
                mf.sourceFile    = p->sourceFile;
            }

            if (mf.ok) { set.ok = true; set.freqs.push_back (std::move (mf)); }
        }

        return set;
    }
}
