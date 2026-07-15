#pragma once
#include <vector>
#include <complex>

// ---------------------------------------------------------------------------
// Speaker — a single subwoofer in the 2D world (pure data, no JUCE).
// Cabinet footprint is fixed by the spec (0.738 m x 0.708 m); driver size is
// irrelevant to the acoustic model (omnidirectional monopole sources).
// ---------------------------------------------------------------------------
struct Speaker
{
    float x          = 50.0f;   // metres, world X
    float y          = 50.0f;   // metres, world Y
    float gainDB     = 0.0f;    // <= 0 dB, 1 dB steps
    float delayMs    = 0.0f;    // milliseconds
    bool  polarityInverted   = false;   // Normal / Reverse
    bool  reverseOrientation = false;   // Forward (+x) / Reverse (-x)
    bool  enabled            = true;
};

// Measured horizontal directivity for one frequency: linear gain vs angle
// (degree-indexed, 360 entries), normalized so the on-axis (0 deg) gain = 1.
struct DirectivityPattern
{
    int                hz = 0;
    std::vector<float> gain;     // 360 entries, linear gain per integer degree
    bool               ok = false;
};

// View modes selectable in the UI / renderer.
enum class ViewMode
{
    SPL          = 0,   // relative SPL heatmap (banded contours)
    Pressure     = 1,   // instantaneous real pressure (interference fringes)
    Interference = 2,   // coherent vs incoherent summation ratio
    Directivity  = 3,   // far-field polar pattern of the array
    MeasuredPolar = 4   // measured horizontal polar readings (.xlsx)
};

struct SimParams
{
    double frequency  = 50.0;    // one of the 13 supported frequencies (Hz)
    double worldW     = 100.0;   // world width  (m)
    double worldH     = 100.0;   // world height (m)
    int    resolution = 400;     // grid cells per axis
    double dBfloor    = -36.0;   // lowest displayed dB (display dynamic range)
    int    colourmap  = 0;       // 0 = SPL contour (spec), others = legacy maps
    bool   bandedSPL  = false;   // true = spec 3 dB contour bands, false = smooth
    bool   octaveSmoothing = true; // 1/3-octave power averaging (realistic SPL)
    ViewMode viewMode = ViewMode::SPL;

    std::vector<Speaker> speakers;

    // Measured directivity (optional). When useMeasuredDirectivity is true and a
    // pattern matching the simulation frequency exists, each source radiates with
    // its measured shape instead of the omnidirectional monopole model.
    std::vector<DirectivityPattern> directivity;
    bool useMeasuredDirectivity = true;
};

struct SimResult
{
    int width  = 0;
    int height = 0;

    double worldW = 100.0;
    double worldH = 100.0;

    // Derived physics (info panel)
    double frequency = 0;
    double lambda    = 0;
    double k         = 0;

    // Field grids (row-major [height x width]) ----------------------------
    std::vector<float> splDB;        // relative SPL in dB (<= 0, floored at dBfloor)
    std::vector<float> pressure;     // normalised real pressure in [-1, 1]
    std::vector<float> interference; // coherence ratio in [0, 1] (1 = constructive)

    // Far-field polar pattern: 720 normalised magnitudes (0..1), 0.5 deg step
    std::vector<float> polarMag;

    int    activeSpeakers = 0;
    double minDisplayedDB = -18.0;
    bool   usedMeasuredDirectivity = false;   // true if a measured pattern was applied
    int    measuredDirectivityHz   = 0;       // which reading frequency was used (0 = none)
};

// ---------------------------------------------------------------------------
// AcousticEngine — pure C++ acoustic field solver.
//
// Each enabled speaker is modelled as an omnidirectional monopole with a mild
// orientation-dependent front/back bias. For every grid point the complex
// pressure contributions of all speakers are summed, then SPL / pressure /
// interference grids and a far-field polar pattern are derived.
// ---------------------------------------------------------------------------
class AcousticEngine
{
public:
    static SimResult compute (const SimParams& p);

    // dB thresholds for the spec colour contour (0, -3, ... -18).
    static constexpr double kColourStepDB = 3.0;

private:
    // Orientation directivity: subtle cardioid-like bias toward facing dir.
    static double orientationGain (double facingAngle, double angleToPoint);
};
