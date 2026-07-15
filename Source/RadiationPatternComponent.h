#pragma once
#include <JuceHeader.h>
#include "AcousticEngine.h"
#include "MeasurementData.h"
#include "LayoutLayer.h"
#include <vector>
#include <functional>

// ---------------------------------------------------------------------------
// RadiationPatternComponent — 2D world renderer.
//
// Draws the simulated field (SPL / pressure / interference) or the far-field
// directivity polar plot over a 30 x 30 m world, with zoom & pan, a grid
// overlay, and interactive speaker markers (click to select, drag to move).
// Field recomputation is owned by MainComponent; this component only scales
// the cached image, so zoom/pan never trigger a recompute.
// ---------------------------------------------------------------------------
class RadiationPatternComponent : public juce::Component
{
public:
    RadiationPatternComponent();

    void updateData (const SimResult& result, const SimParams& params);
    void setSpeakers (const std::vector<Speaker>& speakers, int selectedIndex);
    void setMeasuredData (const MeasuredSet& measured);
    void setMeasuredFrequency (int hz);
    void setMeasuredDistance (float distanceM);

    void setShowGrid (bool b) { showGrid_ = b; repaint(); }
    bool showGrid() const noexcept { return showGrid_; }

    // Imported reference layout (image / DXF) drawn under the field. The
    // component holds a pointer to the shared layer owned by MainComponent.
    void setLayoutLayer (LayoutLayer* layer) { layout_ = layer; repaint(); }
    void setLayoutEditMode (bool b) { layoutEditMode_ = b; repaint(); }
    void setLayoutSnap (bool b) { layoutSnap_ = b; }

    std::function<void()> onLayoutMoved;   // fired after the layer is dragged

    void resetView();
    void zoomIn();
    void zoomOut();
    void refreshView() { repaint(); }

    std::function<void(int)>               onSpeakerSelected;   // index (-1 = none)
    std::function<void(int, float, float)> onSpeakerMoved;      // index, x, y (m)

    void paint (juce::Graphics&) override;
    void resized() override;

    void mouseDown      (const juce::MouseEvent&) override;
    void mouseDrag      (const juce::MouseEvent&) override;
    void mouseUp        (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    void buildImage();
    void fitView();
    void clampViewToField();   // never show empty space around the heatmap

    juce::Rectangle<int> plotArea() const;     // component minus colour bar
    float worldScaleX() const;                 // pixels per metre (X)
    float worldScaleY() const;                 // pixels per metre (Y)
    float worldScale() const;                  // average — for marker / hit sizes
    juce::Point<float> worldToScreen (float wx, float wy) const;
    juce::Point<float> screenToWorld (float sx, float sy) const;
    int  speakerHitTest (juce::Point<float> screenPt) const;

    void drawField     (juce::Graphics&, juce::Rectangle<int> bounds);
    void drawLayout    (juce::Graphics&, juce::Rectangle<int> bounds);
    void drawGrid      (juce::Graphics&, juce::Rectangle<int> bounds);
    static double niceStep (double rawMetres);
    void drawSpeakers  (juce::Graphics&, juce::Rectangle<int> bounds);
    void drawColourbar (juce::Graphics&, juce::Rectangle<int> bounds);
    void drawPolarPlot (juce::Graphics&, juce::Rectangle<int> bounds);
    void drawMeasuredPolar (juce::Graphics&, juce::Rectangle<int> bounds);
    const MeasuredFreq* measuredForHz (int hz) const;

    SimResult           result_;
    SimParams           params_;
    std::vector<Speaker> speakers_;
    int                 selected_ = -1;
    juce::Image         fieldImage_;
    bool                hasData_ = false;
    MeasuredSet         measured_;
    int                 measuredHz_ = 80;
    float               measuredDistanceM_ = 0.5f;
    bool                showGrid_ = true;
    LayoutLayer*        layout_ = nullptr;   // not owned
    bool                layoutEditMode_ = false;
    bool                layoutSnap_ = false;

    // View transform — independent X/Y scales so 100 x 100 fills the plot.
    float              baseScaleX_ = 1.0f;      // px/m to fit world width
    float              baseScaleY_ = 1.0f;      // px/m to fit world height
    float              zoom_       = 1.0f;
    juce::Point<float> origin_     { 0.0f, 0.0f }; // px offset of world top-left
    bool               viewInit_   = false;

    // Interaction state
    enum class Drag { None, Pan, Speaker, Layer } drag_ = Drag::None;
    int                draggedSpeaker_ = -1;
    juce::Point<float> lastMouse_;

    static constexpr int   kColourbarW = 86;
    static constexpr float kCabW = 0.738f;   // cabinet width  (m)
    static constexpr float kCabD = 0.708f;   // cabinet depth  (m)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RadiationPatternComponent)
};
