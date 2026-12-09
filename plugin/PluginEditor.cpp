// Conversations — editor: a conversation you can read, settings in plain words.
#include "PluginEditor.h"

using ui::u8;
using SliderAtt = juce::AudioProcessorValueTreeState::SliderAttachment;
using ButtonAtt = juce::AudioProcessorValueTreeState::ButtonAttachment;
using ComboAtt = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

namespace {

constexpr int W = DialogueEditor::kW, H = DialogueEditor::kH;
constexpr int kHeaderH = 64, kFooterH = 32;

juce::String fmtS(float s) { return juce::String(s, 1) + " s"; }

juce::String noteName(int m) {
    static const char* n[] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    return u8(n[((m % 12) + 12) % 12]) + juce::String(m / 12 - 1);
}

juce::String keyText(int root, int scale) {
    if (root < 0) return "---";
    return u8(lpfd::Harmony::pcName(root)) + " " + u8(lpfd::Harmony::scaleName(scale));
}

juce::String chordText(int root, int chord) {
    if (root < 0) return "---";
    return juce::String(lpfd::Harmony::pcLetter(root)) + lpfd::Harmony::chordSuffix(chord);
}

void setParam(DialogueProcessor& p, const char* id, float value) {
    if (auto* prm = p.apvts.getParameter(id)) {
        prm->beginChangeGesture();
        prm->setValueNotifyingHost(prm->convertTo0to1(value));
        prm->endChangeGesture();
    }
}
float getParam(DialogueProcessor& p, const char* id) { return p.apvts.getRawParameterValue(id)->load(); }

ui::Look& lookOf(juce::Component& c) { return static_cast<ui::Look&>(c.getLookAndFeel()); }

// A framed panel.
void panel(juce::Graphics& g, const ui::Palette& p, juce::Rectangle<int> r) {
    g.setColour(p.panel);
    g.fillRect(r);
    g.setColour(p.line);
    g.drawRect(r.toFloat(), p.lineW);
}

void styleButton(juce::TextButton& b, const juce::String& icon = {}, bool accent = false, float fontSize = 15.f) {
    if (icon.isNotEmpty()) b.getProperties().set("icon", icon);
    if (accent) b.getProperties().set("accent", true);
    b.getProperties().set("fontSize", fontSize);
    b.setWantsKeyboardFocus(true);
}

// ------------------------------------------------------------------ a question-slider
struct QSlider : juce::Component {
    juce::String question, low, high;
    std::function<juce::String(double)> sentence;
    ui::Slider s;
    std::unique_ptr<SliderAtt> att;

    QSlider(DialogueProcessor& p, const char* id, const juce::String& q, const juce::String& lo, const juce::String& hi,
            std::function<juce::String(double)> sent)
        : question(q), low(lo), high(hi), sentence(std::move(sent)) {
        addAndMakeVisible(s);
        att = std::make_unique<SliderAtt>(p.apvts, id, s);
        if (auto* prm = p.apvts.getParameter(id)) s.defaultValue = prm->convertFrom0to1(prm->getDefaultValue());
        s.setTitle(q);
        s.setDescription(lo + u8(" ↔ ") + hi);
        s.textFromValueFunction = [this](double v) { return sentence ? sentence(v) : juce::String(v); };
        s.onValueChange = [this] { repaint(); };
        setTitle(q);
    }
    void resized() override {
        auto r = getLocalBounds();
        r.removeFromTop(20);
        auto row = r.removeFromTop(28);
        row.removeFromLeft(86);
        row.removeFromRight(86);
        s.setBounds(row);
    }
    void paint(juce::Graphics& g) override {
        auto& L = lookOf(*this);
        const auto& p = L.pal();
        auto r = getLocalBounds();
        ui::text(g, question, r.removeFromTop(20), L.body(15.f, true), p.fg);
        auto row = r.removeFromTop(28);
        ui::text(g, low, row.removeFromLeft(82), L.body(13.f), p.muted);
        ui::text(g, high, row.removeFromRight(82), L.body(13.f), p.muted, juce::Justification::centredRight);
        ui::text(g, sentence ? sentence(s.getValue()) : juce::String(), r.removeFromTop(20), L.body(13.5f), p.fg);
        g.setColour(p.hair);
        g.fillRect(0, getHeight() - 1, getWidth(), 1);
    }
};

// ------------------------------------------------------------------ detection band
// Two handles on a logarithmic frequency axis: the lowest and highest pitch it listens for.
// Each handle is a real (invisible) slider: Tab reaches it, arrows move it, a screen reader
// reads it. The mouse is handled here so that both can be dragged on one track.
static juce::String hzText(double v) {
    return v >= 1000.0 ? juce::String(v / 1000.0, v >= 10000.0 ? 0 : 1) + " kHz" : juce::String(juce::roundToInt(v)) + " Hz";
}

// A two-handle range on one axis (log Hz, or linear dB). Each handle is a real (invisible)
// slider: Tab reaches it, arrows move it, a screen reader reads it; the mouse is handled here.
struct RangeSlider : juce::Component, private juce::Timer {
    struct Config {
        const char* lowId; const char* highId;
        juce::String title, lowTitle, lowDesc, highTitle, highDesc;
        double vMin, vMax;
        bool logScale;
        double minRatioOrGap;                                   // log: high >= low * r; linear: high >= low + r
        std::function<juce::String(double)> fmt;
        std::vector<std::pair<double, juce::String>> ticks;
        std::function<juce::String(double, double)> sentence;
        std::function<float()> marker;                          // value to mark, or NaN
    };
    DialogueProcessor& proc;
    Config cfg;
    ui::Slider lo, hi;
    std::unique_ptr<SliderAtt> loAtt, hiAtt;
    ui::Slider* dragging = nullptr;
    float marker = std::numeric_limits<float>::quiet_NaN();
    bool dimmed = false;

    RangeSlider(DialogueProcessor& p, Config c) : proc(p), cfg(std::move(c)) {
        setTitle(cfg.title);
        setFocusContainerType(FocusContainerType::focusContainer);
        auto setup = [this](ui::Slider& s, const char* id, const juce::String& title, const juce::String& desc) {
            addAndMakeVisible(s);
            s.setAlpha(0.f);
            s.setInterceptsMouseClicks(false, false);
            s.setTitle(title);
            s.setDescription(desc);
            if (auto* prm = proc.apvts.getParameter(id)) s.defaultValue = prm->convertFrom0to1(prm->getDefaultValue());
            s.textFromValueFunction = [this](double v) { return cfg.fmt(v); };
            s.onValueChange = [this] { resized(); repaint(); };
        };
        setup(lo, cfg.lowId, cfg.lowTitle, cfg.lowDesc);
        setup(hi, cfg.highId, cfg.highTitle, cfg.highDesc);
        loAtt = std::make_unique<SliderAtt>(proc.apvts, cfg.lowId, lo);
        hiAtt = std::make_unique<SliderAtt>(proc.apvts, cfg.highId, hi);
        startTimerHz(15);
    }

    juce::Rectangle<int> track() const { return getLocalBounds().withTrimmedTop(26).withHeight(30).reduced(10, 0); }
    double unitOf(double v) const {
        v = juce::jlimit(cfg.vMin, cfg.vMax, v);
        return cfg.logScale ? std::log(v / cfg.vMin) / std::log(cfg.vMax / cfg.vMin) : (v - cfg.vMin) / (cfg.vMax - cfg.vMin);
    }
    float xOf(double v) const { const auto t = track(); return (float)t.getX() + (float)t.getWidth() * (float)unitOf(v); }
    double valueOf(float x) const {
        const auto t = track();
        const double u = juce::jlimit(0.0, 1.0, (double)(x - (float)t.getX()) / juce::jmax(1, t.getWidth()));
        return cfg.logScale ? cfg.vMin * std::pow(cfg.vMax / cfg.vMin, u) : cfg.vMin + u * (cfg.vMax - cfg.vMin);
    }
    double limitLow(double v) const { return cfg.logScale ? juce::jmin(v, hi.getValue() / cfg.minRatioOrGap) : juce::jmin(v, hi.getValue() - cfg.minRatioOrGap); }
    double limitHigh(double v) const { return cfg.logScale ? juce::jmax(v, lo.getValue() * cfg.minRatioOrGap) : juce::jmax(v, lo.getValue() + cfg.minRatioOrGap); }
    void resized() override {
        const auto t = track();
        lo.setBounds(juce::roundToInt(xOf(lo.getValue())) - 9, t.getY(), 18, t.getHeight());
        hi.setBounds(juce::roundToInt(xOf(hi.getValue())) - 9, t.getY(), 18, t.getHeight());
    }
    void timerCallback() override {
        if (!isShowing() || !cfg.marker) return;
        const float m = cfg.marker();
        if (std::isnan(m) != std::isnan(marker) || (!std::isnan(m) && std::abs(m - marker) > 0.05f)) { marker = m; repaint(); }
    }
    void mouseDown(const juce::MouseEvent& e) override {
        if (dimmed) return;
        const float x = (float)e.x;
        dragging = std::abs(x - xOf(lo.getValue())) <= std::abs(x - xOf(hi.getValue())) ? &lo : &hi;
        if (auto* prm = proc.apvts.getParameter(dragging == &lo ? cfg.lowId : cfg.highId)) prm->beginChangeGesture();
        mouseDrag(e);
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        if (!dragging) return;
        const double v = valueOf((float)e.x);
        dragging->setValue(dragging == &lo ? limitLow(v) : limitHigh(v), juce::sendNotificationSync);
    }
    void mouseUp(const juce::MouseEvent&) override {
        if (dragging)
            if (auto* prm = proc.apvts.getParameter(dragging == &lo ? cfg.lowId : cfg.highId)) prm->endChangeGesture();
        dragging = nullptr;
    }
    void mouseDoubleClick(const juce::MouseEvent& e) override {
        if (dimmed) return;
        auto& s = std::abs((float)e.x - xOf(lo.getValue())) <= std::abs((float)e.x - xOf(hi.getValue())) ? lo : hi;
        s.setValue(s.defaultValue, juce::sendNotificationSync);
    }
    void setDimmed(bool d) {
        if (d == dimmed) return;
        dimmed = d;
        lo.setEnabled(!d); hi.setEnabled(!d);
        repaint();
    }

    void paint(juce::Graphics& g) override {
        auto& L = lookOf(*this);
        const auto& p = L.pal();
        auto r = getLocalBounds();
        auto head = r.removeFromTop(20);
        ui::text(g, cfg.title, head, L.body(15.f, true), p.fg);
        ui::text(g, cfg.fmt(lo.getValue()) + u8(" – ") + cfg.fmt(hi.getValue()), head, L.mono(13.f), dimmed ? p.muted : p.fg,
                 juce::Justification::centredRight);
        const auto t = track();
        g.setColour(p.meterOff);
        g.fillRect(t.reduced(0, 10));
        const float x0 = xOf(lo.getValue()), x1 = xOf(hi.getValue());
        g.setColour(dimmed ? p.muted : p.fg);
        g.fillRect(juce::Rectangle<float>(x0, (float)t.getY() + 10.f, x1 - x0, (float)t.getHeight() - 20.f));
        if (!std::isnan(marker)) {
            const float xm = xOf(marker);
            g.setColour(p.signal);
            g.fillRect(xm - 1.5f, (float)t.getY() + 2.f, 3.f, (float)t.getHeight() - 4.f);
        }
        if (!dimmed)
            for (auto* s : {&lo, &hi}) {
                const auto b = s->getBounds().toFloat().reduced(2.f, 0.f);
                g.setColour(p.bg);
                g.fillRect(b);
                g.setColour(p.line);
                g.drawRect(b, p.lineW);
                g.fillRect(b.getCentreX() - 1.f, b.getY() + 7.f, 2.f, b.getHeight() - 14.f);
            }
        auto ticks = getLocalBounds().withTrimmedTop(t.getBottom() + 2).withHeight(16);
        for (auto& [v, label] : cfg.ticks) {
            const float x = xOf(v);
            g.setColour(p.hair);
            g.fillRect(x, (float)t.getBottom() - 2.f, 1.f, 4.f);
            ui::text(g, label, juce::Rectangle<int>(juce::roundToInt(x) - 20, ticks.getY(), 40, 16), L.mono(10.5f), p.muted,
                     juce::Justification::centred);
        }
        auto sent = getLocalBounds().withTrimmedTop(ticks.getBottom() + 4).withHeight(20);
        ui::text(g, cfg.sentence(lo.getValue(), hi.getValue()), sent, L.body(13.f), p.fg);
        g.setColour(p.hair);
        g.fillRect(0, getHeight() - 1, getWidth(), 1);
    }
};

static std::unique_ptr<RangeSlider> makeFreqRange(DialogueProcessor& proc) {
    RangeSlider::Config c;
    c.lowId = "lowcut"; c.highId = "highcut";
    c.title = u8("Pitches it listens for");
    c.lowTitle = u8("Low cut");
    c.lowDesc = u8("Lowest pitch it listens for. Below it, sounds are filtered out: rumble, wind, handling noise.");
    c.highTitle = u8("High cut");
    c.highDesc = u8("Highest pitch it listens for.");
    c.vMin = 30.0; c.vMax = 12000.0; c.logScale = true; c.minRatioOrGap = 1.5;
    c.fmt = [](double v) { return hzText(v); };
    for (double f : {50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0})
        c.ticks.push_back({f, f >= 1000.0 ? juce::String((int)(f / 1000)) + "k" : juce::String((int)f)});
    c.sentence = [](double lo, double hi) {
        return u8("Below ") + hzText(lo) + u8(" it filters out rumble and wind. Notes above ") + hzText(hi) + u8(" are not heard as pitches.");
    };
    c.marker = [&proc] {
        const float m = proc.uiHearing.load() ? proc.uiPitch.load() : 0.f;
        return m > 0.f ? (float)(440.0 * std::pow(2.0, (m - 69.0) / 12.0)) : std::numeric_limits<float>::quiet_NaN();
    };
    return std::make_unique<RangeSlider>(proc, std::move(c));
}

static std::unique_ptr<RangeSlider> makeLoudRange(DialogueProcessor& proc) {
    RangeSlider::Config c;
    c.lowId = "vellow"; c.highId = "velhigh";
    c.title = u8("Your soft and loud (audio)");
    c.lowTitle = u8("Softest attack");
    c.lowDesc = u8("An attack this soft, or softer, counts as the softest velocity.");
    c.highTitle = u8("Loudest attack");
    c.highDesc = u8("An attack this loud, or louder, counts as the loudest velocity.");
    c.vMin = -66.0; c.vMax = 0.0; c.logScale = false; c.minRatioOrGap = 6.0;
    c.fmt = [](double v) { return juce::String(juce::roundToInt(v)) + " dB"; };
    for (double d : {-60.0, -48.0, -36.0, -24.0, -12.0, 0.0}) c.ticks.push_back({d, juce::String((int)d)});
    c.sentence = [&proc](double lo, double hi) {
        if (getParam(proc, "velauto") > 0.5f) return juce::String(u8("Auto: it learns the range of your attacks. The orange mark is your last attack."));
        return u8("Attacks from ") + juce::String(juce::roundToInt(lo)) + u8(" to ") + juce::String(juce::roundToInt(hi))
               + u8(" dB use the whole velocity range. The orange mark is your last attack.");
    };
    c.marker = [&proc] {
        const float d = proc.uiAttackDb.load();
        return d > -66.f ? d : std::numeric_limits<float>::quiet_NaN();
    };
    return std::make_unique<RangeSlider>(proc, std::move(c));
}

// The scale it plays in, on a one-octave keyboard: in Fixed the key you click is the root,
// in Custom each key turns a note on or off. Each key is a button (Tab, Space, screen reader).
struct ScaleKeys : juce::Component, private juce::Timer {
    DialogueProcessor& proc;
    juce::OwnedArray<juce::TextButton> keys;
    juce::ComboBox type;
    std::unique_ptr<ComboAtt> typeAtt;
    int shownMask = -1, shownMode = -1, shownRoot = -1;

    explicit ScaleKeys(DialogueProcessor& p) : proc(p) {
        setTitle(u8("Notes of the scale"));
        setFocusContainerType(FocusContainerType::focusContainer);
        for (int i = 0; i < 12; ++i) {
            auto* b = keys.add(new juce::TextButton(lpfd::Harmony::pcName(i)));
            b->setClickingTogglesState(false);
            b->onClick = [this, i] { clicked(i); };
            addAndMakeVisible(b);
        }
        for (int i = 0; i < lpfd::Harmony::NumScales; ++i) type.addItem(lpfd::Harmony::scaleName(i), i + 1);
        type.setTitle(u8("Scale type"));
        addAndMakeVisible(type);
        typeAtt = std::make_unique<ComboAtt>(proc.apvts, "scaletype", type);
        startTimerHz(10);
    }
    int mode() const { return juce::roundToInt(getParam(proc, "scalemode")); }
    void clicked(int pc) {
        const int m = mode();
        if (m == 2) setParam(proc, "scaleroot", (float)pc);
        else if (m == 3) {
            int mask = juce::roundToInt(getParam(proc, "scalecustom"));
            mask ^= 1 << pc;
            if (mask == 0) mask = 1 << pc;                     // never empty
            setParam(proc, "scalecustom", (float)mask);
        }
        refresh();
    }
    void timerCallback() override { refresh(); }
    void refresh() {
        const int m = mode(), mask = proc.uiAnswerScale.load(), root = juce::roundToInt(getParam(proc, "scaleroot"));
        if (m == shownMode && mask == shownMask && root == shownRoot) return;
        shownMode = m; shownMask = mask; shownRoot = root;
        for (int i = 0; i < 12; ++i) {
            auto* b = keys[i];
            const bool in = m == 1 ? true : (mask >> i & 1) != 0;
            b->setToggleState(in, juce::dontSendNotification);
            b->getProperties().set("root", m == 2 && i == root);
            b->setEnabled(m == 2 || m == 3);
            juce::String d = juce::String(lpfd::Harmony::pcName(i)) + (in ? u8(": in the scale") : u8(": not in the scale"));
            if (m == 2) d += i == root ? u8(", root.") : u8(". Click to make it the root.");
            else if (m == 3) d += u8(". Click to switch it.");
            b->setDescription(d);
        }
        type.setEnabled(m == 2);
        repaint();
    }
    void resized() override {
        auto r = getLocalBounds().withTrimmedTop(24);
        auto row = r.removeFromTop(42);
        r.removeFromTop(8);
        type.setBounds(r.removeFromTop(40).withTrimmedLeft(64).withWidth(juce::jmin(260, r.getWidth() - 64)));
        const int kw = row.getWidth() / 12;
        for (int i = 0; i < 12; ++i) keys[i]->setBounds(row.getX() + i * kw, row.getY(), kw - 2, row.getHeight());
    }
    void paint(juce::Graphics& g) override {
        auto& L = lookOf(*this);
        const auto& p = L.pal();
        const int m = mode();
        const juce::String what = m == 0 ? u8("Auto: the scale it hears from you (here, what it plays in now).")
                                : m == 1 ? u8("Free: every note is allowed.")
                                : m == 2 ? u8("Fixed: click a key for the root, pick the type on the right.")
                                         : u8("Custom: click the notes you want.");
        ui::text(g, what, getLocalBounds().removeFromTop(20), L.body(13.f), p.fg);
        ui::text(g, u8("Type"), juce::Rectangle<int>(0, type.getY(), 60, type.getHeight()), L.body(14.f, true), m == 2 ? p.fg : p.muted);
    }
    void paintOverChildren(juce::Graphics& g) override {
        auto& L = lookOf(*this);
        const auto& p = L.pal();
        for (auto* b : keys) {
            auto r = b->getBounds().toFloat();
            const bool in = b->getToggleState();
            g.setColour(in ? p.fg : p.bg);
            g.fillRect(r);
            g.setColour(p.line);
            g.drawRect(r, p.lineW);
            if ((bool)b->getProperties()["root"]) { g.setColour(p.signal); g.fillRect(r.removeFromBottom(6.f)); }
            ui::text(g, b->getButtonText(), b->getBounds(), L.mono(13.f), in ? p.bg : p.muted, juce::Justification::centred);
        }
    }
};

// ------------------------------------------------------------------ header bits
struct StepChip : juce::Button {
    juce::String num, label, value;
    StepChip(const juce::String& n, const juce::String& l) : juce::Button(l), num(n), label(l) { setWantsKeyboardFocus(true); }
    void paintButton(juce::Graphics& g, bool over, bool) override {
        auto& L = lookOf(*this);
        const auto& p = L.pal();
        auto r = getLocalBounds();
        g.setColour(over ? p.raised : p.bg);
        g.fillRect(r);
        g.setColour(p.line);
        g.drawRect(r.toFloat(), p.lineW);
        auto badge = r.removeFromLeft(r.getHeight()).reduced(4);
        g.setColour(p.fg);
        g.fillRect(badge);
        ui::text(g, num, badge, L.mono(15.f), p.bg, juce::Justification::centred);
        r.removeFromLeft(8);
        ui::text(g, label, r.removeFromTop(r.getHeight() / 2).withTrimmedTop(4), L.body(12.f), p.muted, juce::Justification::bottomLeft);
        ui::text(g, value, r.withTrimmedBottom(4), L.body(14.f, true), p.fg, juce::Justification::topLeft);
    }
};

struct SwitchButton : juce::ToggleButton {
    SwitchButton() { setWantsKeyboardFocus(true); }
    void paintButton(juce::Graphics& g, bool over, bool) override {
        auto& L = lookOf(*this);
        const auto& p = L.pal();
        const bool on = getToggleState();
        auto r = getLocalBounds();
        g.setColour(on ? p.fg : (over ? p.raised : p.bg));
        g.fillRect(r);
        g.setColour(p.line);
        g.drawRect(r.toFloat(), p.lineW);
        const juce::Colour ink = on ? p.bg : p.fg;
        auto knob = r.removeFromLeft(58).reduced(8, 11);
        g.setColour(ink);
        g.drawRect(knob.toFloat(), 2.f);
        auto k = knob.reduced(4);
        k = on ? k.removeFromRight(k.getWidth() / 2) : k.removeFromLeft(k.getWidth() / 2);
        g.setColour(on ? p.signal : ink);
        g.fillRect(k);
        ui::text(g, u8("Answer"), r.removeFromTop(r.getHeight() / 2).withTrimmedTop(4), L.body(12.f), ink, juce::Justification::bottomLeft);
        ui::text(g, on ? "ON" : "OFF", r.withTrimmedBottom(4), L.body(15.f, true), ink, juce::Justification::topLeft);
    }
};

// A card that can be picked (welcome screen).
struct Card : juce::Button {
    juce::String title, desc, iconName;
    Card(const juce::String& t, const juce::String& d, const juce::String& i = {}) : juce::Button(t), title(t), desc(d), iconName(i) {
        setWantsKeyboardFocus(true);
        setDescription(d);
    }
    void paintButton(juce::Graphics& g, bool over, bool) override {
        auto& L = lookOf(*this);
        const auto& p = L.pal();
        const bool on = getToggleState();
        auto r = getLocalBounds();
        g.setColour(on ? p.raised : (over ? p.raised : p.bg));
        g.fillRect(r);
        g.setColour(p.line);
        g.drawRect(r.toFloat(), on ? p.lineW * 2.f : p.lineW);
        r = r.reduced(on ? 12 : 10, 8);
        if (iconName.isNotEmpty()) {
            ui::drawIcon(g, iconName, r.removeFromTop(28).removeFromLeft(28).toFloat(), p.fg);
            r.removeFromTop(4);
        }
        ui::text(g, title, r.removeFromTop(20), L.body(15.5f, true), p.fg);
        ui::text(g, desc, r, L.body(13.f), p.muted, juce::Justification::topLeft, 3);
        if (on) {
            auto mark = getLocalBounds().removeFromRight(30).removeFromTop(30).reduced(7);
            g.setColour(p.fg);
            g.fillRect(mark);
            ui::drawIcon(g, "check", mark.toFloat().reduced(1.f), p.bg, 3.f);
        }
    }
};

} // namespace

// =====================================================================================
class Content : public juce::Component {
public:
    Content(DialogueProcessor& p, ui::DisplaySettings& s, DialogueEditor& e, ui::Look& look)
        : proc(p), settings(s), editor(e) {
        setLookAndFeel(&look);
        setTitle("Conversations");
        setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        buildHeader();
        buildStatus();
        buildHearing();
        rightPainter.c = this;
        rightPainter.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(rightPainter);
        buildCharacter();
        buildAdvanced();
        buildRouting();
        buildFooter();
        buildWelcome();
        buildHelp();
        buildDisplay();
        showMain();
        welcome.setVisible(!settings.welcomeDone);
        addMouseListener(this, true);
        built = true;
        setSize(W, H);
    }
    bool built = false;

    ~Content() override { removeMouseListener(this); setLookAndFeel(nullptr); }

    enum class View { Character, Advanced, Routing };

    // --------------------------------------------------------------- refresh from the processor
    void refresh(bool slowTick) {
        phase = proc.uiPhase.load();
        waitProg = proc.uiWaitProgress.load();
        waitRemain = proc.uiWaitRemaining.load();
        silenceWait = proc.uiSilenceWait.load();
        heard = proc.uiHeardInPhrase.load();
        needed = proc.uiEventsNeeded.load();
        memSize = proc.uiMemory.load();
        level = proc.uiLevelDb.load();
        peak = proc.uiInputPeakDb.load();
        pitch = proc.uiPitch.load();
        hearing = proc.uiHearing.load();
        keyRoot = proc.uiKeyRoot.load(); scaleType = proc.uiScale.load();
        chordRoot = proc.uiChordRoot.load(); chordType = proc.uiChord.load();
        nowS = proc.uiNow.load();
        sr = proc.uiSampleRate.load();
        answeringNow = phase == (int)lpfd::Engine::Phase::Answering;

        // answer notes in the last minute (from the conversation history)
        if (slowTick) {
            // the footer button warns when it hears its own notes
            const bool selfNow = proc.uiSelfHeard.load() >= 2 && proc.uiSelfHeardAgo.load() < 30.f;
            const juce::String want = selfNow ? u8("It seems to hear itself: Routing check") : u8("Nothing coming out? Routing check");
            if (diagBtn.getButtonText() != want) diagBtn.setButtonText(want);
        }
        if (slowTick && routing.isVisible()) {
            const int n = proc.timeline().read(tl.data(), (int)tl.size());
            sentLastMinute = 0;
            const double now = (double)nowS / sr;
            for (int i = 0; i < n; ++i)
                if (tl[(size_t)i].kind == lpfd::TimelineEvent::AnswerOn && now - (double)tl[(size_t)i].time / sr < 60.0) ++sentLastMinute;
            tlCount = n;
        }

        // calibration
        const int cs = proc.calibState.load();
        if (cs == 2 && calibShown != 2) {
            setParam(proc, "gate", proc.calibResultDb.load());
            calibShown = 2;
        } else if (cs != 2) calibShown = cs;

        if (slowTick || !settings.reduceMotion) timelineDirty = true;
        tickLearning();
        updateChips();
        repaintLive();
        announce();
    }

    // --------------------------------------------------------------- layout
    void resized() override {
        if (!built) return;
        // header
        auto h = juce::Rectangle<int>(0, 0, W, kHeaderH).reduced(12, 10);
        h.removeFromLeft(236);
        for (auto* c : chips) { c->setBounds(h.removeFromLeft(172)); h.removeFromLeft(8); }
        displayBtn.setBounds(h.removeFromRight(110));
        h.removeFromRight(8);
        helpBtn.setBounds(h.removeFromRight(80));
        h.removeFromRight(8);
        respondBtn.setBounds(h.removeFromRight(124));

        body = juce::Rectangle<int>(0, kHeaderH, W, H - kHeaderH - kFooterH).reduced(12);
        auto b = body;
        rightR = b.removeFromRight(400);
        b.removeFromRight(12);
        statusR = b.removeFromTop(100);
        b.removeFromTop(10);
        hearingR = b.removeFromBottom(116);
        b.removeFromBottom(10);
        timelineR = b;

        // status children
        auto mem = statusR.removeFromRight(196).reduced(14, 0);
        mem.removeFromTop(54);
        auto btns = mem.removeFromTop(34);
        freezeBtn.setBounds(btns.removeFromLeft(80));
        btns.removeFromLeft(6);
        clearBtn.setBounds(btns.removeFromLeft(90));
        statusR = statusR.withRight(statusR.getRight() + 196);

        // hearing children
        {
            auto r = hearingR.reduced(14, 10);
            r.removeFromRight(384);
            r.removeFromTop(48);
            auto row = r.removeFromTop(36);
            measureBtn.setBounds(row.removeFromRight(150).reduced(0, 1));
            row.removeFromRight(8);
            gateSlider.setBounds(row);
        }

        // right panel views
        rightPainter.setBounds(rightR);
        timelineAcc.setBounds(timelineR);
        {
            auto seg = rightR.withHeight(48).reduced(8, 6);
            simpleBtn.setBounds(seg.removeFromLeft(seg.getWidth() / 2));
            expertBtn.setBounds(seg);
        }
        character.setBounds(rightR.withTrimmedTop(50));
        advanced.setBounds(rightR.withTrimmedTop(50));
        routing.setBounds(rightR);
        layoutCharacter();
        layoutAdvanced();
        layoutRouting();

        // footer
        diagBtn.setBounds(juce::Rectangle<int>(W - 330, H - kFooterH, 318, kFooterH).reduced(0, 3));

        // overlays
        welcome.setBounds(0, kHeaderH, W, H - kHeaderH);
        layoutWelcome();
        help.setBounds(getLocalBounds());
        display.setBounds(getLocalBounds());
        layoutDialog(help, helpItems);
        layoutDisplay();
    }

    // --------------------------------------------------------------- painting
    void paint(juce::Graphics& g) override {
        auto& L = lookOf(*this);
        const auto& p = L.pal();
        g.fillAll(p.bg);
        // header
        auto hr = juce::Rectangle<int>(0, 0, W, kHeaderH);
        g.setColour(p.panel);
        g.fillRect(hr);
        g.setColour(p.line);
        g.fillRect(0, kHeaderH - (int)p.lineW, W, (int)p.lineW);
        ui::text(g, "CONVERSATIONS", {16, 10, 230, 28}, L.mono(22.f), p.fg);
        ui::text(g, u8("A partner that listens and answers"), {16, 36, 230, 18}, L.body(12.5f), p.muted);

        paintStatus(g, L, p);
        paintTimeline(g, L, p);
        paintHearing(g, L, p);
        panel(g, p, rightR);
        paintFooter(g, L, p);
    }

    void paintOverChildren(juce::Graphics& g) override {
        const auto& p = lookOf(*this).pal();
        if (settings.flash && answeringNow && !welcome.isVisible()) {
            g.setColour(p.signal);
            g.drawRect(getLocalBounds().toFloat(), 6.f);
        }
        // visible keyboard focus
        if (keyboardMode) {
            if (auto* f = juce::Component::getCurrentlyFocusedComponent())
                if (isParentOf(f) && f->isShowing()) {
                    auto r = getLocalArea(f, f->getLocalBounds()).toFloat().expanded(3.f);
                    g.setColour(p.focus);
                    g.drawRect(r, 3.f);
                }
        }
    }

    void setKeyboardMode(bool k) { if (k != keyboardMode) { keyboardMode = k; repaint(); } }
    void mouseDown(const juce::MouseEvent&) override { setKeyboardMode(false); }

    // --------------------------------------------------------------- keyboard shortcuts
    bool shortcut(const juce::KeyPress& k) {
        if (k == juce::KeyPress::escapeKey) {
            if (help.isVisible()) { closeDialog(help); return true; }
            if (display.isVisible()) { closeDialog(display); return true; }
            if (currentView == View::Routing) { showMain(); return true; }
            return false;
        }
        auto* focused = juce::Component::getCurrentlyFocusedComponent();
        const bool onButton = dynamic_cast<juce::Button*>(focused) != nullptr;
        const juce::juce_wchar c = juce::CharacterFunctions::toLowerCase(k.getTextCharacter());
        // the only shortcut: help (everything else goes to the host: Space for its transport...)
        juce::ignoreUnused(onButton);
        if (c == '?') { openDialog(help); return true; }
        return false;
    }

    void applyTheme() {
        lookOf(*this).setPalette(ui::palette(settings.theme));
        sendLookAndFeelChange();
        repaint();
    }

private:
    // ================================================================ header
    juce::OwnedArray<StepChip> chips;
    SwitchButton respondBtn;
    std::unique_ptr<ButtonAtt> respondAtt;
    juce::TextButton helpBtn{"Help"}, displayBtn{"Display"};

    // the two chips open small menus: what it listens to, where its answers go
    struct ListenPop : juce::Component {
        std::unique_ptr<ui::Choice> source, ear;
        juce::Label noise;
        juce::TextButton measure{u8("Measure silence")}, setup{u8("Run the guided setup again…")};
        std::function<void()> onSetup;
        ListenPop(DialogueProcessor& proc) {
            source = std::make_unique<ui::Choice>(*proc.apvts.getParameter("source"), u8("It listens to"), juce::StringArray{"Audio", "MIDI", "Both"});
            source->labelHeight = 24;
            ear = std::make_unique<ui::Choice>(*proc.apvts.getParameter("mode"), u8("Kind of sound"), juce::StringArray{"Instrument", u8("Bright (voice, birds)")});
            ear->labelHeight = 24;
            ear->onPick = [&proc](int i) {
                setParam(proc, "lowcut", i == 1 ? 100.f : 55.f);
                setParam(proc, "highcut", i == 1 ? 10000.f : 2000.f);
            };
            for (auto* c : std::initializer_list<juce::Component*>{source.get(), ear.get(), &noise, &measure, &setup}) addAndMakeVisible(c);
            styleButton(measure, {}, false, 13.f);
            styleButton(setup, {}, false, 13.f);
            measure.onClick = [&proc] { proc.requestCalibration(); };
            setup.onClick = [this] { if (onSetup) onSetup(); };
            noise.setText(u8("Silence threshold: ") + juce::String(juce::roundToInt(getParam(proc, "gate"))) + " dB", juce::dontSendNotification);
            setSize(340, 290);
        }
        void resized() override {
            auto r = getLocalBounds().reduced(14);
            source->setBounds(r.removeFromTop(70)); r.removeFromTop(8);
            ear->setBounds(r.removeFromTop(70)); r.removeFromTop(10);
            auto row = r.removeFromTop(40);
            measure.setBounds(row.removeFromRight(150));
            noise.setBounds(row);
            r.removeFromTop(10);
            setup.setBounds(r.removeFromTop(44));
        }
    };
    struct OutPop : juce::Component {
        juce::OwnedArray<juce::TextButton> ch;
        juce::TextButton test{u8("Play a test note (C4)")}, routing{u8("Nothing coming out? Routing check")};
        std::function<void()> onRouting;
        juce::Label title{{}, u8("Its answers go out on MIDI channel")};
        OutPop(DialogueProcessor& proc) {
            addAndMakeVisible(title);
            const int cur = juce::roundToInt(getParam(proc, "channel"));
            for (int i = 1; i <= 16; ++i) {
                auto* b = ch.add(new juce::TextButton(juce::String(i)));
                styleButton(*b, {}, false, 13.f);
                b->setTitle(u8("Channel ") + juce::String(i));
                b->setRadioGroupId(99);
                b->setClickingTogglesState(true);
                b->setToggleState(i == cur, juce::dontSendNotification);
                b->onClick = [&proc, i] { setParam(proc, "channel", (float)i); };
                addAndMakeVisible(b);
            }
            styleButton(test, {}, false, 13.f);
            styleButton(routing, "right", false, 13.f);
            routing.getProperties().set("iconRight", true);
            test.onClick = [&proc] { proc.requestTestNote(); };
            routing.onClick = [this] { if (onRouting) onRouting(); };
            addAndMakeVisible(test);
            addAndMakeVisible(routing);
            setSize(330, 230);
        }
        void resized() override {
            auto r = getLocalBounds().reduced(14);
            title.setBounds(r.removeFromTop(24));
            r.removeFromTop(6);
            for (int row = 0; row < 2; ++row) {
                auto line = r.removeFromTop(36);
                const int w = line.getWidth() / 8;
                for (int c = 0; c < 8; ++c) ch[row * 8 + c]->setBounds(line.removeFromLeft(w).reduced(2));
            }
            r.removeFromTop(10);
            test.setBounds(r.removeFromTop(40));
            r.removeFromTop(8);
            routing.setBounds(r.removeFromTop(40));
        }
    };

    void buildHeader() {
        const char* labels[] = {"Listens to", "Answers on"};
        for (int i = 0; i < 2; ++i) {
            auto* c = chips.add(new StepChip(juce::String(i + 1), u8(labels[i])));
            c->setDescription(i == 0 ? u8("Audio or MIDI, kind of sound, silence, guided setup.") : u8("The MIDI channel of its answers, a test note."));
            c->onClick = [this, i, c] {
                juce::Component::SafePointer<Content> safe(this);   // (outlives the menu)
                std::unique_ptr<juce::Component> pop;
                if (i == 0) {
                    auto lp = std::make_unique<ListenPop>(proc);
                    lp->onSetup = [safe, raw = lp.get()] {
                        if (auto* box = raw->findParentComponentOfClass<juce::CallOutBox>()) box->dismiss();
                        juce::MessageManager::callAsync([safe] { if (safe) safe->openWelcome(); }); };
                    pop = std::move(lp);
                } else {
                    auto op = std::make_unique<OutPop>(proc);
                    op->onRouting = [safe, raw = op.get()] {
                        if (auto* box = raw->findParentComponentOfClass<juce::CallOutBox>()) box->dismiss();
                        juce::MessageManager::callAsync([safe] { if (safe) safe->showView(View::Routing); }); };
                    pop = std::move(op);
                }
                pop->setLookAndFeel(&getLookAndFeel());
                juce::CallOutBox::launchAsynchronously(std::move(pop), c->getBounds(), this);
            };
            addAndMakeVisible(c);
        }
        respondBtn.setTitle(u8("Answer"));
        respondBtn.setDescription(u8("Off: it listens and learns without answering."));
        addAndMakeVisible(respondBtn);
        respondAtt = std::make_unique<ButtonAtt>(proc.apvts, "respond", respondBtn);
        styleButton(helpBtn, "help");
        styleButton(displayBtn, "display");
        helpBtn.onClick = [this] { openDialog(help); };
        displayBtn.onClick = [this] { openDialog(display); };
        helpBtn.setDescription(u8("How it works, keyboard shortcuts."));
        displayBtn.setDescription(u8("Theme, text size, accessibility."));
        addAndMakeVisible(helpBtn);
        addAndMakeVisible(displayBtn);
    }

    void updateChips() {
        const int src = juce::roundToInt(getParam(proc, "source"));
        const bool bright = getParam(proc, "mode") > 0.5f;
        juce::String s = src == 1 ? "MIDI keyboard" : (src == 2 ? "Audio + MIDI" : (bright ? u8("Audio · Bright") : u8("Audio · instrument")));
        juce::String r = u8("channel ") + juce::String(juce::roundToInt(getParam(proc, "channel")));
        const int sm = juce::roundToInt(getParam(proc, "scalemode"));
        juce::ignoreUnused(sm);
        const juce::String vals[] = {s, r};
        for (int i = 0; i < 2; ++i)
            if (chips[i]->value != vals[i]) {
                chips[i]->value = vals[i];
                chips[i]->setTitle(chips[i]->label + " : " + vals[i]);
                chips[i]->repaint();
            }
    }

    // ================================================================ status
    juce::TextButton freezeBtn{"Freeze"}, clearBtn{u8("Clear…")};
    std::unique_ptr<ButtonAtt> freezeAtt;
    bool clearArmed = false;
    juce::Rectangle<int> statusR, timelineR, hearingR, rightR, body;

    void buildStatus() {
        freezeBtn.setClickingTogglesState(true);
        styleButton(freezeBtn, {}, false, 14.f);
        freezeBtn.setTitle(u8("Freeze memory"));
        freezeBtn.setDescription(u8("It stops learning, but keeps listening and answering."));
        freezeAtt = std::make_unique<ButtonAtt>(proc.apvts, "freeze", freezeBtn);
        addAndMakeVisible(freezeBtn);
        styleButton(clearBtn, {}, false, 14.f);
        clearBtn.setTitle(u8("Clear memory"));
        clearBtn.setDescription(u8("Forgets everything it heard. Asks for confirmation."));
        clearBtn.onClick = [this] {
            if (!clearArmed) {
                clearArmed = true;
                clearBtn.setButtonText(u8("Confirm"));
                clearBtn.getProperties().set("accent", true);
                clearBtn.repaint();
                juce::Component::SafePointer<Content> safe(this);
                juce::Timer::callAfterDelay(3000, [safe] {
                    if (safe != nullptr) safe->disarmClear();
                });
            } else {
                proc.requestClear();
                disarmClear();
                juce::AccessibilityHandler::postAnnouncement(u8("Memory cleared."), juce::AccessibilityHandler::AnnouncementPriority::medium);
            }
        };
        addAndMakeVisible(clearBtn);
    }

    void disarmClear() {
        clearArmed = false;
        clearBtn.setButtonText(u8("Clear…"));
        clearBtn.getProperties().remove("accent");
        clearBtn.repaint();
    }

    struct StatusText { juce::String word, iconName, text, sub; bool countdown = false; int style = 0; };

    StatusText statusText() const {
        StatusText s;
        const bool respond = getParam(const_cast<DialogueProcessor&>(proc), "respond") > 0.5f;
        const float interrupt = getParam(const_cast<DialogueProcessor&>(proc), "interruption");
        const juce::String key = keyRoot >= 0 ? u8("in ") + keyText(keyRoot, scaleType) : juce::String();
        switch ((lpfd::Engine::Phase)phase) {
        case lpfd::Engine::Phase::Listening:
            s = {u8("LISTENING"), "listen", u8("It's listening to you."), {}, false, 1};
            if (!respond) s.sub = u8("Answering is off: it learns without answering.");
            else if (interrupt <= 0.01f || needed >= 99) s.sub = juce::String(heard) + u8(" notes heard. Waiting for the end of your phrase.");
            else s.sub = juce::String(heard) + u8(" notes heard. May answer from note ") + juce::String(needed) + ".";
            break;
        case lpfd::Engine::Phase::Waiting:
            s = {u8("WAITING"), "wait", respond ? u8("Phrase over. Answering in ") + fmtS(waitRemain) + "."
                                               : u8("Phrase over. Answering is off."), {}, respond, 2};
            break;
        case lpfd::Engine::Phase::Answering:
            s = {u8("ANSWERING"), "answer", u8("It's answering you") + (key.isNotEmpty() ? ", " + key : juce::String()) + ".",
                 interrupt < 0.5f ? u8("It will stop if you start again.") : u8("It keeps going even if you start again."), false, 3};
            break;
        case lpfd::Engine::Phase::Silence:
        default:
            if (memSize == 0 && peak < getParam(const_cast<DialogueProcessor&>(proc), "gate"))
                s = {u8("SILENCE"), "silence", u8("It hears nothing."), u8("Play something, or lower the silence threshold if your signal is quiet."), false, 0};
            else
                s = {u8("YOUR TURN"), "listen", u8("Your turn."), respond ? u8("It will answer once you've played.") : u8("Answering is off."), false, 0};
        }
        return s;
    }

    void paintStatus(juce::Graphics& g, ui::Look& L, const ui::Palette& p) {
        panel(g, p, statusR);
        const auto st = statusText();
        auto r = statusR;
        auto badge = r.removeFromLeft(108);
        juce::Colour bg = p.panel, ink = p.fg;
        if (st.style == 1) { bg = p.fg; ink = p.bg; }
        else if (st.style == 2) { bg = p.raised; }
        else if (st.style == 3) { bg = p.signal; ink = juce::Colour(0xff111111); }
        g.setColour(bg);
        g.fillRect(badge.reduced((int)p.lineW));
        g.setColour(p.line);
        g.fillRect(badge.getRight() - (int)p.lineW, badge.getY(), (int)p.lineW, badge.getHeight());
        ui::drawIcon(g, st.iconName, badge.withTrimmedBottom(26).toFloat().withSizeKeepingCentre(32.f, 32.f).translated(0, 8), ink);
        ui::text(g, st.word, badge.removeFromBottom(34), L.mono(14.f), ink, juce::Justification::centred);

        auto mem = r.removeFromRight(196);
        g.setColour(p.line);
        g.fillRect(mem.getX(), mem.getY(), (int)p.lineW, mem.getHeight());
        mem = mem.reduced(14, 8);
        ui::text(g, u8("Memory"), mem.removeFromTop(18), L.body(13.f), p.muted);
        const bool frozen = getParam(proc, "freeze") > 0.5f;
        ui::text(g, juce::String(memSize) + " notes" + (frozen ? u8(" · frozen") : juce::String()), mem.removeFromTop(26), L.mono(17.f), p.fg);

        r = r.reduced(18, 12);
        ui::text(g, st.text, r.removeFromTop(30), L.body(19.f, true), p.fg);
        if (st.countdown) {
            auto bar = r.removeFromTop(30).withSizeKeepingCentre(r.getWidth(), 12);
            auto label = bar.removeFromRight(150);
            g.setColour(p.bg);
            g.fillRect(bar);
            g.setColour(p.fg);
            g.fillRect(bar.withWidth(juce::roundToInt(bar.getWidth() * waitProg)));
            g.setColour(p.line);
            g.drawRect(bar.toFloat(), p.lineW);
            ui::text(g, u8("silence ") + fmtS(silenceWait - waitRemain) + " / " + fmtS(silenceWait), label.expanded(0, 6),
                     L.mono(11.5f), p.muted, juce::Justification::centredRight);
        } else {
            ui::text(g, st.sub, r.removeFromTop(40), L.body(14.f), p.muted, juce::Justification::topLeft, 2);
        }
    }

    // ================================================================ timeline
    std::vector<lpfd::TimelineEvent> tl = std::vector<lpfd::TimelineEvent>(1600);
    int tlCount = 0;
    bool timelineDirty = true;
    juce::String timelineSummary;

    void paintTimeline(juce::Graphics& g, ui::Look& L, const ui::Palette& p) {
        panel(g, p, timelineR);
        auto r = timelineR;
        auto head = r.removeFromTop(40).reduced(14, 0);
        ui::text(g, u8("The conversation"), head.removeFromLeft(140), L.body(16.f, true), p.fg);
        ui::text(g, u8("· last 12 seconds"), head.removeFromLeft(200), L.body(14.f), p.muted);
        {
            auto lg = head.removeFromRight(150);
            auto a = lg.removeFromLeft(75), b = lg;
            g.setColour(p.fg);
            g.fillRect(a.removeFromLeft(14).withSizeKeepingCentre(12, 12));
            ui::text(g, "You", a.withTrimmedLeft(6), L.body(14.f), p.fg);
            auto d = b.removeFromLeft(14).withSizeKeepingCentre(12, 12).toFloat();
            if (settings.shapes) {
                juce::Path dia;
                dia.addRectangle(d);
                dia.applyTransform(juce::AffineTransform::rotation(juce::MathConstants<float>::pi / 4.f, d.getCentreX(), d.getCentreY()));
                g.setColour(p.signal);
                g.fillPath(dia);
                g.setColour(p.line);
                g.strokePath(dia, juce::PathStrokeType(1.5f));
            } else {
                g.setColour(p.signal);
                g.fillRect(d);
            }
            ui::text(g, "It", b.withTrimmedLeft(6), L.body(14.f), p.fg);
        }
        g.setColour(p.line);
        g.fillRect(timelineR.getX(), timelineR.getY() + 40, timelineR.getWidth(), (int)p.lineW);

        auto axis = r.removeFromBottom(26);
        auto lanes = r;
        auto labels = lanes.removeFromLeft(64);
        g.fillRect(labels.getRight() - (int)p.lineW, lanes.getY(), (int)p.lineW, lanes.getHeight() + 26);
        auto you = lanes.removeFromTop(lanes.getHeight() / 2), him = lanes;
        ui::text(g, "YOU", labels.removeFromTop(you.getHeight()), L.mono(13.f), p.fg, juce::Justification::centred);
        ui::text(g, "IT", labels, L.mono(13.f), p.fg, juce::Justification::centred);
        g.setColour(p.hair);
        g.fillRect(you.getX(), you.getBottom(), you.getWidth(), 1);
        g.setColour(p.line);
        g.fillRect(timelineR.getX(), axis.getY(), timelineR.getWidth(), (int)p.lineW);

        if (timelineDirty) { tlCount = proc.timeline().read(tl.data(), (int)tl.size()); timelineDirty = false; }

        const double span = 12.4, nowPos = 0.965;
        const double now = (double)nowS / sr;
        const float x0 = (float)you.getX(), wpx = (float)you.getWidth();
        auto xOf = [&](double t) { return x0 + (float)((t - (now - span * nowPos)) / span) * wpx; };
        const double tMin = now - span * nowPos;

        // collect notes
        struct N { double on, off; int pitch; int vel; };
        std::vector<N> yn, hn;
        struct T { double t; int reason; float info; };
        std::vector<T> trig;
        double openYou[128], openHim[128];
        int velYou[128] = {}, velHim[128] = {};
        for (int i = 0; i < 128; ++i) openYou[i] = openHim[i] = -1;
        for (int i = 0; i < tlCount; ++i) {
            const auto& e = tl[(size_t)i];
            const double t = (double)e.time / sr;
            switch (e.kind) {
            case lpfd::TimelineEvent::PlayerOn: openYou[e.pitch] = t; velYou[e.pitch] = e.vel; break;
            case lpfd::TimelineEvent::PlayerOff:
                if (e.vel == 255) { openYou[e.pitch] = -1; break; }   // the note first shown for a chord: replaced by its notes
                if (openYou[e.pitch] >= 0) { yn.push_back({openYou[e.pitch], t, e.pitch, velYou[e.pitch]}); openYou[e.pitch] = -1; }
                break;
            case lpfd::TimelineEvent::AnswerOn: openHim[e.pitch] = t; velHim[e.pitch] = e.vel; break;
            case lpfd::TimelineEvent::AnswerOff:
                if (openHim[e.pitch] >= 0) { hn.push_back({openHim[e.pitch], t, e.pitch, velHim[e.pitch]}); openHim[e.pitch] = -1; }
                break;
            case lpfd::TimelineEvent::Trigger: trig.push_back({t, e.reason, e.info}); break;
            default: break;
            }
        }
        for (int i = 0; i < 128; ++i) {
            if (openYou[i] >= 0) yn.push_back({openYou[i], now, i, velYou[i]});
            if (openHim[i] >= 0) hn.push_back({openHim[i], now, i, velHim[i]});
        }

        g.saveState();
        g.reduceClipRegion(you.getUnion(him));
        // group notes into phrases: for you, by gaps; for him, by the answer they belong to
        auto groupOf = [&](const N& n) {
            int gi = -1;
            for (int k = 0; k < (int)trig.size(); ++k) if (trig[(size_t)k].t <= n.on + 0.02) gi = k;
            return gi;
        };
        int lastLabelEnd = -100000;
        auto drawLane = [&](std::vector<N>& v, juce::Rectangle<int> lane, bool isHim) {
            if (v.empty()) return;
            std::sort(v.begin(), v.end(), [](const N& a, const N& b) { return a.on < b.on; });
            int lo = 127, hi = 0;
            for (auto& n : v) { lo = std::min(lo, n.pitch); hi = std::max(hi, n.pitch); }
            if (hi - lo < 12) { const int mid = (lo + hi) / 2; lo = mid - 6; hi = mid + 6; }
            size_t i = 0;
            int phraseCount = 0;
            while (i < v.size()) {
                size_t j = i;
                double end = v[i].off;
                const int gi = isHim ? groupOf(v[i]) : -1;
                while (j + 1 < v.size()) {
                    const bool sameGroup = isHim && gi >= 0 ? groupOf(v[j + 1]) == gi : v[j + 1].on - end < 0.35;
                    if (!sameGroup) break;
                    ++j;
                    end = std::max(end, v[j].off);
                }
                if (end >= tMin) {
                    const float a = xOf(v[i].on) - 4.f, b = xOf(end) + 4.f;
                    auto box = juce::Rectangle<float>(a, lane.getY() + lane.getHeight() * 0.16f, juce::jmax(8.f, b - a), lane.getHeight() * 0.58f);
                    g.setColour(isHim ? p.signal : p.fg);
                    g.fillRect(box);
                    g.setColour(p.line);
                    g.drawRect(box, p.lineW);
                    const juce::Colour noteC = isHim ? juce::Colour(0xff111111) : p.bg;
                    for (size_t k = i; k <= j; ++k) {
                        const float nx = xOf(v[k].on), nw = std::max(3.f, xOf(v[k].off) - nx - 1.f);
                        const float ny = box.getBottom() - 6.f - (box.getHeight() - 14.f) * (float)(v[k].pitch - lo) / (float)(hi - lo);
                        // thickness = velocity (2 to 9 px): you can see how hard it heard you, and answers
                        const float th = v[k].vel > 0 ? 2.f + 7.f * (float)v[k].vel / 127.f : 5.f;
                        g.setColour(noteC);
                        g.fillRect(nx, ny - th * 0.5f, nw, th);
                    }
                    if (isHim && settings.shapes) {
                        juce::Path dia;
                        auto d = juce::Rectangle<float>(9.f, 9.f).withCentre({box.getX() + 2.f, box.getY()});
                        dia.addRectangle(d);
                        dia.applyTransform(juce::AffineTransform::rotation(juce::MathConstants<float>::pi / 4.f, d.getCentreX(), d.getCentreY()));
                        g.setColour(p.signal);
                        g.fillPath(dia);
                        g.setColour(p.line);
                        g.strokePath(dia, juce::PathStrokeType(1.5f));
                    }
                    // why it answered, under its answer (skipped if it would overlap the previous one)
                    if (isHim && gi >= 0) {
                        const auto& t = trig[(size_t)gi];
                        juce::String why = t.reason == lpfd::TimelineEvent::Silence ? u8("after ") + fmtS(t.info) + u8(" of silence")
                                         : t.reason == lpfd::TimelineEvent::Reflex ? u8("reflex")
                                         : t.reason == lpfd::TimelineEvent::Held ? u8("over your held note")
                                         : t.reason == lpfd::TimelineEvent::PlayAlong ? u8("plays along at ") + juce::String(juce::roundToInt(t.info)) + " BPM"
                                         : u8("cut in after ") + juce::String((int)t.info) + " notes";
                        const auto f = L.body(12.5f);
                        const int tw = (int)juce::GlyphArrangement::getStringWidth(f, why) + 4;
                        const int tx = juce::jmin((int)a, lane.getRight() - tw - 4);
                        if (tx > lastLabelEnd + 10) {
                            ui::text(g, why, juce::Rectangle<int>(tx, lane.getBottom() - 22, tw, 18), f, p.muted);
                            lastLabelEnd = tx + tw;
                        }
                    }
                    ++phraseCount;
                }
                i = j + 1;
            }
            (isHim ? phrasesHim : phrasesYou) = phraseCount;
        };
        phrasesHim = phrasesYou = 0;
        drawLane(yn, you, false);
        drawLane(hn, him, true);
        g.restoreState();

        // axis + now
        for (int s = -12; s <= 0; s += 2) {
            const float x = xOf(now + s);
            ui::text(g, s == 0 ? "0 s" : juce::String(s) + " s", juce::Rectangle<int>((int)x - (s == 0 ? 40 : 20), axis.getY() + 4, 40, 18),
                     L.mono(11.f), p.muted, s == 0 ? juce::Justification::centredRight : juce::Justification::centred);
        }
        const float nx = xOf(now);
        g.setColour(p.signal);
        g.fillRect(nx - 1.f, (float)you.getY(), 2.f, (float)(him.getBottom() - you.getY()));
        auto tag = juce::Rectangle<int>((int)nx - 104, you.getY() + 6, 104, 18);
        g.fillRect(tag);
        ui::text(g, "NOW", tag, L.mono(11.f), juce::Colour(0xff111111), juce::Justification::centred);

        // summary for screen readers
        juce::String sum = phrasesYou == 0 && phrasesHim == 0 ? u8("Nothing in the last 12 seconds.")
                         : u8("In the last 12 seconds: you played ") + juce::String(phrasesYou) + u8(" phrase(s), it answered ")
                               + juce::String(phrasesHim) + u8(" time(s).");
        if (sum != timelineSummary) { timelineSummary = sum; timelineAcc.setTitle(sum); }
    }
    int phrasesYou = 0, phrasesHim = 0;
    juce::Component timelineAcc;   // an invisible element that carries the summary

    // ================================================================ hearing
    ui::Slider gateSlider;
    std::unique_ptr<SliderAtt> gateAtt;
    juce::TextButton measureBtn{"Measure silence"};
    int calibShown = 0;

    void buildHearing() {
        addAndMakeVisible(gateSlider);
        gateAtt = std::make_unique<SliderAtt>(proc.apvts, "gate", gateSlider);
        gateSlider.defaultValue = -55.0;
        gateSlider.setTitle("Silence threshold");
        gateSlider.setDescription(u8("Below this level it's silence. The orange mark on the meter."));
        gateSlider.textFromValueFunction = [](double v) { return juce::String(juce::roundToInt(v)) + " dB"; };
        gateSlider.onValueChange = [this] { repaint(hearingR); };
        styleButton(measureBtn, "wave", false, 14.f);
        measureBtn.setDescription(u8("Don't play for 3 seconds: it measures the room noise and sets the threshold just above it."));
        measureBtn.onClick = [this] { proc.requestCalibration(); };
        addAndMakeVisible(measureBtn);
        addAndMakeVisible(timelineAcc);
        timelineAcc.setInterceptsMouseClicks(false, false);
        timelineAcc.setAccessible(true);
    }

    void paintHearing(juce::Graphics& g, ui::Look& L, const ui::Palette& p) {
        panel(g, p, hearingR);
        auto r = hearingR;
        auto read = r.removeFromRight(384);
        g.setColour(p.line);
        g.fillRect(read.getX(), read.getY(), (int)p.lineW, read.getHeight());
        auto cell = [&](juce::Rectangle<int> c, const juce::String& label, const juce::String& v, bool sep) {
            if (sep) { g.setColour(p.line); g.fillRect(c.getRight() - (int)p.lineW, c.getY(), (int)p.lineW, c.getHeight()); }
            c = c.reduced(12, 0);
            ui::text(g, label, c.withTrimmedTop(26).withHeight(18), L.body(13.f), p.muted);
            ui::text(g, v, c.withTrimmedTop(46).withHeight(32), L.mono(v.length() > 9 ? 15.f : 20.f), p.fg);
        };
        const bool src = getParam(proc, "source") >= 0.5f;
        const int chordSize = proc.uiChordSize.load();   // a chord by ear: how many notes
        if (chordSize >= 2) cell(read.removeFromLeft(76), "Notes", juce::String(chordSize), true);
        else cell(read.removeFromLeft(76), "Note", hearing && pitch > 0.f ? noteName(juce::roundToInt(pitch)) : (src ? juce::String("MIDI") : "---"), true);
        cell(read.removeFromLeft(166), "Scale", ui::upper(keyText(keyRoot, scaleType)), true);
        cell(read.removeFromLeft(72), "Chord", chordText(chordRoot, chordType), true);
        {
            const float bpm = proc.uiPulseBpm.load();
            cell(read, proc.uiPlayingAlong.load() ? u8("Along") : u8("Pulse"),
                 bpm > 0.f ? juce::String(juce::roundToInt(bpm)) + (proc.uiPulseDiv.load() == 3 ? u8("/3") : juce::String()) : juce::String("---"), false);
        }

        r = r.reduced(14, 10);
        auto title = r.removeFromTop(20);
        ui::text(g, u8("What it hears"), title.removeFromLeft(130), L.body(16.f, true), p.fg);
        const float gate = getParam(proc, "gate");
        ui::text(g, "threshold " + juce::String(juce::roundToInt(gate)) + " dB", title, L.body(13.f), p.muted, juce::Justification::centredRight);
        auto meter = r.removeFromTop(26).reduced(0, 4);
        const int n = 40;
        const float segW = (float)meter.getWidth() / n;
        for (int i = 0; i < n; ++i) {
            const float db = -80.f + (i + 0.5f) * 60.f / n;
            const bool lit = db <= level;
            g.setColour(lit ? (db < gate ? p.muted : p.fg) : p.meterOff);
            g.fillRect(meter.getX() + i * segW + 1.f, (float)meter.getY(), segW - 2.f, (float)meter.getHeight());
        }
        const float gx = meter.getX() + meter.getWidth() * juce::jlimit(0.f, 1.f, (gate + 80.f) / 60.f);
        g.setColour(p.signal);
        g.fillRect(gx - 2.f, (float)meter.getY() - 4.f, 4.f, (float)meter.getHeight() + 8.f);
        auto row = r.removeFromTop(36);

        const int cs = proc.calibState.load();
        juce::String note;
        if (cs == 1) note = u8("Measuring silence… don't play (") + juce::String(juce::roundToInt(proc.calibProgress.load() * 100)) + " %)";
        else if (cs == 2) note = u8("Room noise ") + juce::String(juce::roundToInt(proc.calibNoiseDb.load())) + u8(" dB: threshold set to ")
                                 + juce::String(juce::roundToInt(proc.calibResultDb.load())) + " dB.";
        if (note.isNotEmpty()) ui::text(g, note, r.removeFromTop(18), L.body(12.5f), cs == 1 ? p.signalText : p.muted);
    }

    // ================================================================ right: Simple / Expert
    // Simple: the three questions. Expert: every setting, in categories that open and close
    // (remembered). A setting that doesn't apply right now is greyed, and its category says why.
    // The mouse wheel only ever scrolls: no slider moves under it.
    juce::Component character, advanced, routing;
    juce::TextButton simpleBtn{u8("Simple")}, expertBtn{u8("Expert")};
    juce::OwnedArray<QSlider> charSliders;
    juce::Label simpleNote;
    View currentView = View::Character;

    QSlider* charQ(juce::Component& parent, const char* id) {
        auto* q = makeQ(id);
        charSliders.add(q);
        parent.addAndMakeVisible(q);
        return q;
    }

    // the sliders' questions and sentences, shared by Simple and Expert
    QSlider* makeQ(const char* id) {
        const juce::String k(id);
        auto key = [this] { return keyRoot >= 0 ? keyText(keyRoot, scaleType) : u8("the detected scale"); };
        if (k == "patience")
            return new QSlider(proc, "patience", u8("When does it answer?"), u8("Plays along"), u8("At the end"), [this](double v) {
                if (v < lpfd::Engine::kPlayAlongZone) {
                    if (getParam(proc, "groove") < 0.1f) return juce::String(u8("Plays along needs “Follows your rhythm”: for now, every note."));
                    const float bpm = proc.uiPulseBpm.load();
                    return bpm > 0.f ? u8("Plays along with you on your pulse (") + juce::String(juce::roundToInt(bpm)) + u8(" BPM), a bar behind.")
                                     : juce::String(u8("Plays along once it finds your pulse. Until then: every note."));
                }
                if (v < 0.18) return u8("It answers every note, without waiting.");
                return u8("It listens to about ") + juce::String(1 + juce::roundToInt(v * v * 15)) + u8(" notes, or ")
                       + fmtS((float)(0.08 + 1.92 * std::pow(v, 1.5))) + u8(" of silence.");
            });
        if (k == "interruption")
            return new QSlider(proc, "interruption", u8("Does it cut in?"), "Never", "Often", [](double v) {
                return v < 0.03 ? u8("Never over you: it waits for a pause, and stops if you start again.")
                     : v < 0.5 ? u8("Sometimes (") + juce::String(juce::roundToInt(v * 200)) + u8(" % of the time), and stops if you start again.")
                               : u8("As soon as its patience allows, even over you.");
            });
        if (k == "groove")
            return new QSlider(proc, "groove", u8("Follows your rhythm"), u8("Free"), u8("Your groove"), [this](double v) {
                if (v < 0.1) return juce::String(u8("Free timing: it doesn't look for a pulse."));
                const float bpm = proc.uiPulseBpm.load();
                const juce::String how = v > 0.7 ? u8("keeps your patterns, tight") : u8("takes your patterns, loosely");
                return bpm > 0.f ? u8("On your pulse (") + juce::String(juce::roundToInt(bpm)) + u8(" BPM): ") + how + "."
                                 : u8("No pulse in your playing yet. Then it ") + how + ".";
            });
        if (k == "length")
            return new QSlider(proc, "length", u8("How much does it say?"), u8("A little"), u8("A lot"), [](double v) {
                return u8("About ") + juce::String(juce::jmax(1, juce::roundToInt(6 * v))) + u8(" notes for every 6 it heard.");
            });
        if (k == "random")
            return new QSlider(proc, "random", u8("How close to you?"), u8("Your notes"), u8("Its own"), [key](double v) {
                return v < 0.15 ? u8("Only what it heard from you, developed.")
                     : v < 0.55 ? u8("Your motifs, with a few notes of its own in ") + key() + "."
                                : u8("Mostly its own ideas, in ") + key() + ".";
            });
        if (k == "contrast")
            return new QSlider(proc, "contrast", u8("Imitates or contradicts?"), "Imitates", "Contradicts", [](double v) {
                return v < 0.25 ? u8("Follows your register, rhythm and contour.")
                     : v < 0.6 ? u8("Sometimes it imitates, sometimes it opposes.")
                               : u8("Goes the other way: other register, other rhythm.");
            });
        if (k == "fidelity")
            return new QSlider(proc, "fidelity", u8("It quotes you"), "Snippets", "Long passages", [](double v) {
                return v < 0.3 ? u8("Freely recombines your phrases.") : v < 0.7 ? u8("Quotes short fragments.") : u8("Quotes long passages.");
            });
        if (k == "memory")
            return new QSlider(proc, "memory", u8("It remembers"), u8("Last notes"), "Everything", [](double v) {
                return u8("About ") + juce::String(juce::roundToInt(8.0 * std::pow(2.0, v * 9.0))) + u8(" notes.");
            });
        if (k == "humanize")
            return new QSlider(proc, "humanize", "Feel", "Machine", "Human", [](double v) {
                return v < 0.1 ? u8("Instant, strict timing, even dynamics.")
                               : u8("Phrases like you: leans into the peak, broadens the end, breathes.");
            });
        if (k == "chords")
            return new QSlider(proc, "chords", u8("Chords"), u8("One voice"), u8("Chords"), [](double v) {
                return v < 0.03 ? u8("A single line (it answers your chords with chords).")
                     : v < 0.4 ? u8("A second voice (a third or sixth below) on its long notes.")
                     : v < 0.7 ? u8("A second voice and a bass note held under the phrase.")
                               : u8("Full chords: four voices and a bass, moving as little as possible.");
            });
        if (k == "arpeggio")
            return new QSlider(proc, "arpeggio", u8("Arpeggio"), u8("Together"), u8("Broken"), [](double v) {
                return v < 0.05 ? u8("Its chords are struck together (strummed, if you strum).")
                                : u8("Its chords are broken, note after note, over ") + juce::String(juce::roundToInt(v * 100)) + u8("% of each chord.");
            });
        if (k == "sensitivity")
            return new QSlider(proc, "sensitivity", u8("Attack sensitivity"), "Little", "A lot", [](double v) {
                return v > 0.7 ? u8("Hears soft notes and re-plucks, but also finger noise.")
                     : v < 0.3 ? u8("Only clear attacks.") : u8("Balanced.");
            });
        if (k == "scale")
            return new QSlider(proc, "scale", "It stays in the scale", "Loosely", "Always", [](double v) {
                return u8("In the scale ") + juce::String(juce::roundToInt(v * 100)) + u8("% of the time.");
            });
        if (k == "sustain")
            return new QSlider(proc, "sustain", u8("Held notes"), u8("Lets go"), u8("Holds with you"), [](double v) {
                return v < 0.03 ? u8("Its notes keep their own length.")
                     : v > 0.97 ? u8("While you hold a note, it holds its own, and lets go with you.")
                                : u8("Often holds its note as long as you hold yours (") + juce::String(juce::roundToInt(v * 100)) + " %).";
            });
        if (k == "bend")
            return new QSlider(proc, "bend", u8("Bends and vibrato"), u8("Ignores"), u8("Follows"), [](double v) {
                return v < 0.03 ? u8("Its notes stay straight (it still glides where you glide).")
                                : u8("Follows your bends and vibrato with pitch bend (") + juce::String(juce::roundToInt(v * 100)) + " %).";
            });
        if (k == "velamount")
            return new QSlider(proc, "velamount", u8("How much"), u8("Flat"), u8("Exaggerated"), [this](double v) {
                const int m = juce::roundToInt(getParam(proc, "velmode"));
                const juce::String what = m == 0 ? u8("your last notes, accent by accent")
                                        : m == 1 ? u8("the phrase it quotes")
                                                 : u8("the opposite of you (soft when you are loud)");
                return v < 0.05 ? u8("Every note at your current level.")
                                : u8("Follows ") + what + (v > 1.05 ? u8(", exaggerated (") : u8(" (")) + juce::String(juce::roundToInt(v * 100)) + " %).";
            });
        if (k == "velfixed")
            return new QSlider(proc, "velfixed", u8("Fixed velocity"), "1", "127", [](double v) {
                return u8("Every note at velocity ") + juce::String(juce::roundToInt(v)) + ".";
            });
        jassertfalse;
        return nullptr;
    }

    void buildCharacter() {
        addAndMakeVisible(character);
        character.setTitle(u8("Simple"));
        character.setFocusContainerType(FocusContainerType::focusContainer);
        charQ(character, "patience");
        charQ(character, "random");
        charQ(character, "length");
        simpleNote.setText(u8("Each question is the main setting of a group. Expert has the finer ones; switching changes no setting."),
                           juce::dontSendNotification);
        simpleNote.setFont(lookOf(*this).body(13.f));
        simpleNote.setJustificationType(juce::Justification::topLeft);
        simpleNote.setMinimumHorizontalScale(1.f);
        character.addAndMakeVisible(simpleNote);
        for (auto* b : {&simpleBtn, &expertBtn}) {
            styleButton(*b, {}, false, 15.f);
            b->setRadioGroupId(4711);
            b->setClickingTogglesState(true);
            addAndMakeVisible(b);
        }
        simpleBtn.setDescription(u8("The three questions."));
        expertBtn.setDescription(u8("Every setting, by category."));
        simpleBtn.onClick = [this] { if (simpleBtn.getToggleState()) { settings.expert = false; settings.save(); showMain(); } };
        expertBtn.onClick = [this] { if (expertBtn.getToggleState()) { settings.expert = true; settings.save(); showMain(); } };
    }

    void layoutCharacter() {
        auto r = character.getLocalBounds().reduced(14, 0);
        r.removeFromTop(10);
        for (auto* q : charSliders) { q->setBounds(r.removeFromTop(78)); r.removeFromTop(14); }
        simpleNote.setColour(juce::Label::textColourId, lookOf(*this).pal().muted);
        simpleNote.setBounds(r.removeFromTop(60));
    }

    // ================================================================ right: Expert
    juce::Viewport advView;
    juce::Component advInner;
    juce::TextButton routeBack{"Back"};
    std::unique_ptr<ui::Choice> earChoice, gridChoice, sourceChoice, bendChoice;
    std::unique_ptr<RangeSlider> band, loudRange;
    std::unique_ptr<ScaleKeys> scaleKeys;
    std::unique_ptr<ui::Choice> velChoice, scaleChoice;
    juce::OwnedArray<QSlider> advSliders;
    juce::ComboBox lowBox, highBox, inBox, outBox;
    std::unique_ptr<ComboAtt> inAtt;
    juce::ToggleButton thruBtn{u8("Also send your MIDI playing out")};
    juce::ToggleButton velAutoBtn{u8("Soft and loud: learn them by itself")};
    std::unique_ptr<ButtonAtt> velAutoAtt;
    std::unique_ptr<ButtonAtt> thruAtt;
    struct Strip : juce::Component {
        DialogueProcessor* proc = nullptr;
        void paint(juce::Graphics& g) override {
            auto& L = lookOf(*this);
            const auto& p = L.pal();
            const int lo = juce::roundToInt(getParam(*proc, "low")), hi = juce::roundToInt(getParam(*proc, "high"));
            auto r = getLocalBounds();
            const float w = (float)r.getWidth() / 9.f;
            for (int o = 0; o < 9; ++o) {
                const int m0 = (o + 1) * 12, m1 = m0 + 12;
                const bool in = m1 > lo && m0 < hi;
                auto c = juce::Rectangle<float>(r.getX() + o * w, (float)r.getY(), w, (float)r.getHeight());
                g.setColour(in ? p.fg : p.bg);
                g.fillRect(c);
                ui::text(g, "C" + juce::String(o), c.toNearestInt(), L.mono(11.f), in ? p.bg : p.muted, juce::Justification::centred);
                if (o) { g.setColour(p.line); g.fillRect(c.getX(), c.getY(), 1.f, c.getHeight()); }
            }
            g.setColour(p.line);
            g.drawRect(r.toFloat(), p.lineW);
        }
    } strip;
    // two labelled boxes side by side (range, channels)
    struct Pair : juce::Component {
        juce::Label la, lb;
        juce::Component *a = nullptr, *b = nullptr;
        void resized() override {
            const int cw = (getWidth() - 10) / 2;
            la.setBounds(0, 0, cw, 22); lb.setBounds(cw + 10, 0, cw, 22);
            if (a) a->setBounds(0, 24, cw, 44);
            if (b) b->setBounds(cw + 10, 24, cw, 44);
        }
    };
    Pair rangePair, chanPair;
    // a category's header: + / −, its name, and a summary of its settings
    struct CatHeader : juce::Button {
        juce::String summary;
        bool open = false;
        CatHeader(const juce::String& n) : juce::Button(n) { setTitle(n); }
        void paintButton(juce::Graphics& g, bool over, bool) override {
            auto& L = lookOf(*this);
            const auto& p = L.pal();
            if (over) { g.setColour(p.fg.withAlpha(0.05f)); g.fillRect(getLocalBounds()); }
            g.setColour(p.line);
            g.fillRect(0, getHeight() - (int)p.lineW, getWidth(), (int)p.lineW);
            auto r = getLocalBounds().reduced(4, 0);
            ui::text(g, open ? u8("−") : "+", r.removeFromLeft(22), L.mono(16.f), p.fg);
            ui::text(g, summary, r.removeFromRight(juce::jmin(190, r.getWidth() / 2)), L.body(12.5f), p.muted, juce::Justification::centredRight);
            ui::text(g, getButtonText(), r, L.body(15.f, true), p.fg);
            if (hasKeyboardFocus(false)) { g.setColour(p.focus); g.drawRect(getLocalBounds(), 2); }
        }
    };
    struct Row { juce::Component* c; int h; std::function<juce::String()> notNow; };   // notNow: why it doesn't apply ("" = it does)
    struct Category { CatHeader* header; std::vector<Row> rows; juce::Label* why; std::function<juce::String()> summary; };
    juce::OwnedArray<CatHeader> catHeaders;
    juce::OwnedArray<juce::Label> catWhy;
    std::vector<Category> cats;

    juce::Label* advLabel(const juce::String& t, bool bold, float size = 15.f) {
        auto* l = new juce::Label({}, t);
        l->setFont(lookOf(*this).body(size, bold));
        l->setJustificationType(juce::Justification::topLeft);
        l->setMinimumHorizontalScale(1.f);   // (wraps rather than squeezes)
        return l;
    }

    void buildAdvanced() {
        addChildComponent(advanced);
        advanced.setTitle(u8("Expert"));
        advanced.setFocusContainerType(FocusContainerType::focusContainer);
        advanced.addAndMakeVisible(advView);
        advView.setViewedComponent(&advInner, false);
        advView.setScrollBarsShown(true, false);
        auto addQ = [this](const char* id) { auto* q = advSliders.add(makeQ(id)); advInner.addChildComponent(q); return q; };
        auto add = [this](juce::Component& c) { advInner.addChildComponent(c); return &c; };
        const auto src = [this] { return juce::roundToInt(getParam(proc, "source")); };
        const auto vm = [this] { return juce::roundToInt(getParam(proc, "velmode")); };
        auto category = [this](const juce::String& name, std::vector<Row> rows, std::function<juce::String()> summary) {
            const int i = (int)cats.size();
            auto* h = catHeaders.add(new CatHeader(name));
            h->onClick = [this, i] { settings.openCats ^= (1 << i); settings.save(); layoutAdvanced(); };
            advInner.addAndMakeVisible(h);
            auto* why = catWhy.add(advLabel({}, false, 12.5f));
            advInner.addChildComponent(why);
            cats.push_back({h, std::move(rows), why, std::move(summary)});
        };
        auto pct = [this](const char* id) { return juce::String(juce::roundToInt(getParam(proc, id) * 100)) + " %"; };

        // 1. when it answers
        gridChoice = std::make_unique<ui::Choice>(*proc.apvts.getParameter("grid"), u8("On the song's grid"),
                                                  juce::StringArray{"Free", "1/4", "1/8", "1/16", "Auto"});
        gridChoice->labelHeight = 24;
        category(u8("When it answers"), {{addQ("patience"), 78, {}}, {addQ("interruption"), 78, {}}, {addQ("groove"), 78, {}},
                                         {addQ("length"), 78, {}}, {add(*gridChoice), 70, {}}},
                 [this] {
                     const int g = juce::roundToInt(getParam(proc, "grid"));
                     const char* gn[] = {"free time", "on 1/4", "on 1/8", "on 1/16", "grid: auto"};
                     return u8("after ") + fmtS((float)(0.08 + 1.92 * std::pow(getParam(proc, "patience"), 1.5f))) + u8(" · ") + u8(gn[juce::jlimit(0, 4, g)]);
                 });
        // 2. imitation
        category(u8("Imitation"), {{addQ("contrast"), 78, {}}, {addQ("random"), 78, {}}, {addQ("fidelity"), 78, {}}, {addQ("memory"), 78, {}}},
                 [this] { return (getParam(proc, "contrast") < 0.4f ? u8("imitates") : u8("contradicts")) + u8(" · its own notes ")
                                 + juce::String(juce::roundToInt(getParam(proc, "random") * 100)) + " %"; });
        // 3. feel and expression
        velChoice = std::make_unique<ui::Choice>(*proc.apvts.getParameter("velmode"), u8("Dynamics of its notes"),
                                                 juce::StringArray{u8("Follows you"), u8("Imitates"), u8("Opposite"), u8("Fixed")});
        velChoice->labelHeight = 24;
        velAutoBtn.getProperties().set("desc", u8("Learns how soft and loud you play. Off: set it below."));
        velAutoBtn.getProperties().set("topAlign", true);
        velAutoBtn.setDescription(u8("Learns how soft and loud you play. Off: set it below."));
        velAutoAtt = std::make_unique<ButtonAtt>(proc.apvts, "velauto", velAutoBtn);
        loudRange = makeLoudRange(proc);
        bendChoice = std::make_unique<ui::Choice>(*proc.apvts.getParameter("bendrange"), u8("Your synth's bend range (semitones), for its glides"),
                                                  juce::StringArray{u8("±2"), u8("±12"), u8("±24"), u8("±48")});
        bendChoice->labelHeight = 24;
        category(u8("Feel and expression"),
                 {{addQ("humanize"), 78, {}},
                  {add(*velChoice), 70, {}},
                  {addQ("velamount"), 78, [vm] { return vm() == 3 ? u8("how much: not with Fixed") : juce::String(); }},
                  {addQ("velfixed"), 78, [vm] { return vm() != 3 ? u8("fixed velocity: only with Fixed") : juce::String(); }},
                  {add(velAutoBtn), 52, [vm, src] { return src() == 1 ? u8("soft and loud: only by ear") : vm() == 3 ? u8("soft and loud: not with Fixed") : juce::String(); }},
                  {loudRange.get(), 100, [this, vm, src] {
                       return src() == 1 || vm() == 3 ? u8("your loudness range: only by ear, not with Fixed")
                            : getParam(proc, "velauto") > 0.5f ? u8("your loudness range: it learns it by itself") : juce::String(); }},
                  {addQ("sustain"), 78, {}}, {addQ("bend"), 78, {}}, {add(*bendChoice), 70, {}},
                  {addQ("chords"), 78, {}}, {addQ("arpeggio"), 78, {}}},
                 [this, pct] { return u8("feel ") + pct("humanize") + u8(" · chords ") + pct("chords"); });
        advInner.addChildComponent(*loudRange);
        // 4. ear
        earChoice = std::make_unique<ui::Choice>(*proc.apvts.getParameter("mode"), u8("Listening type"),
                                                 juce::StringArray{"Instrument", "Bright"},
                                                 juce::StringArray{u8("Guitar, keys, bass, chords · 55 Hz – 2 kHz"), u8("Voice, birds · 100 Hz – 10 kHz")});
        earChoice->onPick = [this](int i) {
            setParam(proc, "lowcut", i == 1 ? 100.f : 55.f);
            setParam(proc, "highcut", i == 1 ? 10000.f : 2000.f);
        };
        band = makeFreqRange(proc);
        advInner.addChildComponent(*band);
        auto byEar = [src](const juce::String& what) { return [src, what] { return src() == 1 ? what + u8(": it listens to MIDI only") : juce::String(); }; };
        category(u8("Ear"), {{add(*earChoice), 56, byEar(u8("listening type"))}, {band.get(), 100, byEar(u8("pitches"))},
                             {addQ("sensitivity"), 78, byEar(u8("attack sensitivity"))}},
                 [this, src] { return src() == 1 ? u8("MIDI only") : (getParam(proc, "mode") > 0.5f ? u8("Bright · ") : u8("Instrument · "))
                                      + hzText(getParam(proc, "lowcut")) + u8("–") + hzText(getParam(proc, "highcut")); });
        // 5. scale
        scaleChoice = std::make_unique<ui::Choice>(*proc.apvts.getParameter("scalemode"), u8("The scale it answers in"),
                                                   juce::StringArray{u8("Auto"), u8("Free"), u8("Fixed"), u8("Custom")});
        scaleChoice->labelHeight = 24;
        scaleKeys = std::make_unique<ScaleKeys>(proc);
        const auto sm = [this] { return juce::roundToInt(getParam(proc, "scalemode")); };
        category(u8("Scale"), {{add(*scaleChoice), 70, {}},
                               {scaleKeys.get(), 116, [sm] { return sm() < 2 ? u8("the keyboard: only with Fixed or Custom") : juce::String(); }},
                               {addQ("scale"), 78, [sm] { return sm() == 1 ? u8("staying in the scale: Free has no scale") : juce::String(); }}},
                 [this, sm] { const int m = sm(); return m == 1 ? u8("free") : m == 2 ? u8("fixed") : m == 3 ? u8("custom")
                                                    : u8("auto · ") + (keyRoot >= 0 ? keyText(keyRoot, scaleType) : u8("listening")); });
        advInner.addChildComponent(*scaleKeys);
        // 6. range
        strip.proc = &proc;
        auto fillBox = [this](juce::ComboBox& b, const char* id, const juce::String& title) {
            for (int m = 24; m <= 108; m += 12) b.addItem(noteName(m), m + 1);
            b.setTitle(title);
            b.onChange = [this, &b, id] { setParam(proc, id, (float)(b.getSelectedId() - 1)); strip.repaint(); };
        };
        fillBox(lowBox, "low", u8("Lowest note"));
        fillBox(highBox, "high", u8("Highest note"));
        auto pair = [this](Pair& pr, const juce::String& a, const juce::String& b, juce::Component& ca, juce::Component& cb) {
            for (auto* l : {&pr.la, &pr.lb}) { l->setFont(lookOf(*this).body(15.f, true)); pr.addAndMakeVisible(l); }
            pr.la.setText(a, juce::dontSendNotification);
            pr.lb.setText(b, juce::dontSendNotification);
            pr.a = &ca; pr.b = &cb;
            pr.addAndMakeVisible(ca); pr.addAndMakeVisible(cb);
            advInner.addChildComponent(pr);
        };
        pair(rangePair, u8("Its lowest note"), u8("Its highest note"), lowBox, highBox);
        category(u8("Its range"), {{add(strip), 34, {}}, {&rangePair, 70, {}}},
                 [this] { return noteName(juce::roundToInt(getParam(proc, "low"))) + u8(" – ") + noteName(juce::roundToInt(getParam(proc, "high"))); });
        // 7. MIDI
        sourceChoice = std::make_unique<ui::Choice>(*proc.apvts.getParameter("source"), u8("It listens to"),
                                                    juce::StringArray{"Audio", "MIDI", "Audio + MIDI"});
        sourceChoice->labelHeight = 24;
        inBox.addItem("All", 1);
        for (int i = 1; i <= 16; ++i) inBox.addItem(juce::String(i), i + 1);
        inBox.setTitle(u8("MIDI channel it listens to"));
        inAtt = std::make_unique<ComboAtt>(proc.apvts, "midiin", inBox);
        for (int i = 1; i <= 16; ++i) outBox.addItem(juce::String(i), i);
        outBox.setTitle(u8("MIDI channel for answers"));
        outBox.onChange = [this] { setParam(proc, "channel", (float)outBox.getSelectedId()); };
        pair(chanPair, u8("Listens to channel"), u8("Answers on channel"), inBox, outBox);
        thruBtn.getProperties().set("desc", u8("One synth plays both your notes and its answers."));
        thruBtn.getProperties().set("topAlign", true);
        thruBtn.setDescription(u8("One synth plays both your notes and its answers."));
        thruAtt = std::make_unique<ButtonAtt>(proc.apvts, "thru", thruBtn);
        category(u8("MIDI"), {{add(*sourceChoice), 70, {}}, {&chanPair, 70, {}},
                              {add(thruBtn), 52, [src] { return src() == 0 ? u8("MIDI thru: it listens to audio only") : juce::String(); }}},
                 [this] {
                     const int in = juce::roundToInt(getParam(proc, "midiin"));
                     return u8("in ") + (in == 0 ? juce::String("all") : juce::String(in)) + u8(" · out ") + juce::String(juce::roundToInt(getParam(proc, "channel")));
                 });
    }

    void layoutAdvanced() {
        advView.setBounds(advanced.getLocalBounds().reduced(2, 4));
        const int w = advView.getWidth() - 12;
        int y = 0;
        const auto& p = lookOf(*this).pal();
        for (int i = 0; i < (int)cats.size(); ++i) {
            auto& c = cats[(size_t)i];
            const bool open = (settings.openCats >> i) & 1;
            c.header->open = open;
            c.header->summary = c.summary ? c.summary() : juce::String();
            c.header->setBounds(6, y, w - 12, 46);
            c.header->setDescription(open ? u8("Open. Click to close.") : u8("Closed: ") + c.header->summary);
            c.header->repaint();
            y += 46;
            juce::StringArray why;
            if (open) y += 10;
            for (auto& r : c.rows) {
                r.c->setVisible(open);
                const juce::String reason = r.notNow ? r.notNow() : juce::String();
                r.c->setEnabled(reason.isEmpty());
                r.c->setAlpha(reason.isEmpty() ? 1.f : 0.38f);
                if (reason.isNotEmpty()) why.add(reason);
                if (open) { r.c->setBounds(20, y, w - 34, r.h); y += r.h + 8; }
            }
            c.why->setColour(juce::Label::textColourId, p.muted);
            c.why->setText(why.isEmpty() ? juce::String() : u8("Greyed: ") + why.joinIntoString("; ") + ".", juce::dontSendNotification);
            const bool showWhy = open && !why.isEmpty();
            c.why->setVisible(showWhy);
            if (showWhy) {
                const int lines = 1 + c.why->getText().length() / 50;
                c.why->setBounds(20, y, w - 34, 18 * lines);
                y += 18 * lines + 6;
            }
            if (open) y += 6;
        }
        advInner.setSize(w, y + 10);
        advSignature = advSignatureNow();
    }

    juce::String advSignature;
    juce::String advSignatureNow() const {
        juce::String r;
        for (auto& c : cats) {
            for (auto& row : c.rows) r << ((row.notNow && row.notNow().isNotEmpty()) ? "0" : "1");
            r << (c.summary ? c.summary() : juce::String());
        }
        return r;
    }

public:
    void showMain() {
        simpleBtn.setToggleState(!settings.expert, juce::dontSendNotification);
        expertBtn.setToggleState(settings.expert, juce::dontSendNotification);
        showView(settings.expert ? View::Advanced : View::Character);
    }

private:
    void syncAdvancedBoxes() {
        const int lo = juce::roundToInt(getParam(proc, "low")), hi = juce::roundToInt(getParam(proc, "high"));
        auto pick = [](juce::ComboBox& b, int m) {
            const int id = juce::jlimit(24, 108, (m + 6) / 12 * 12) + 1;
            if (b.getSelectedId() != id) b.setSelectedId(id, juce::dontSendNotification);
        };
        pick(lowBox, lo);
        pick(highBox, hi);
        const int ch = juce::roundToInt(getParam(proc, "channel"));
        if (outBox.getSelectedId() != ch) outBox.setSelectedId(ch, juce::dontSendNotification);
    }

    // ================================================================ right: routing
    juce::TextButton testBtn{"Play a test note (C4)"};
    juce::OwnedArray<juce::TextButton> hostBtns;
    bool tested = false;
    juce::Rectangle<int> checksR, stepsR;

    void buildRouting() {
        addChildComponent(routing);
        routing.setTitle("Routing");
        routing.setFocusContainerType(FocusContainerType::focusContainer);
        styleButton(routeBack, "left", false, 14.f);
        routeBack.setTitle(u8("Back"));
        routeBack.onClick = [this] { showMain(); };
        routing.addAndMakeVisible(routeBack);
        styleButton(testBtn, "play", true, 15.f);
        testBtn.setDescription(u8("Sends a C4 on the output channel. You should hear it from your synth."));
        testBtn.onClick = [this] {
            proc.requestTestNote();
            tested = true;
            testBtn.setButtonText("Play the test note again");
            routing.repaint();
            juce::AccessibilityHandler::postAnnouncement(u8("Test note sent."), juce::AccessibilityHandler::AnnouncementPriority::medium);
        };
        routing.addAndMakeVisible(testBtn);
        const char* hosts[] = {"Reaper", "Ableton Live", "Standalone"};
        for (int i = 0; i < 3; ++i) {
            auto* b = hostBtns.add(new juce::TextButton(hosts[i]));
            styleButton(*b, {}, false, 14.f);
            b->setRadioGroupId(5200);
            b->setToggleState(i == settings.host, juce::dontSendNotification);
            b->onClick = [this, i] {
                settings.host = i;
                settings.save();
                for (int k = 0; k < hostBtns.size(); ++k) hostBtns[k]->setToggleState(k == i, juce::dontSendNotification);
                routing.repaint();
            };
            routing.addAndMakeVisible(b);
        }
        routing.setPaintingIsUnclipped(false);
    }

    void layoutRouting() {
        auto r = routing.getLocalBounds();
        auto top = r.removeFromTop(56).reduced(10, 6);
        routeBack.setBounds(top.removeFromLeft(110));
        r = r.reduced(14, 6);
        checksR = r.removeFromTop(3 * 66);
        r.removeFromTop(10);
        testBtn.setBounds(r.removeFromTop(50));
        r.removeFromTop(30);
        r.removeFromTop(24);
        auto tabs = r.removeFromTop(44);
        const int bw = (tabs.getWidth() + 4) / 3;
        for (int i = 0; i < hostBtns.size(); ++i)
            hostBtns[i]->setBounds(tabs.getX() + i * (bw - 2), tabs.getY(), i == 2 ? tabs.getRight() - (tabs.getX() + i * (bw - 2)) : bw, 44);
        stepsR = r.withTrimmedTop(-2).withHeight(3 * 64 + 20);
    }

    void paintRouting(juce::Graphics& g, ui::Look& L, const ui::Palette& p) {
        if (!routing.isVisible()) return;
        auto off = routing.getPosition();
        ui::text(g, "Routing", juce::Rectangle<int>(off.x + 130, off.y + 6, 240, 44), L.body(16.f, true), p.fg);
        const float gate = getParam(proc, "gate");
        const int src = juce::roundToInt(getParam(proc, "source"));
        const bool audioOk = src == 1 || peak > gate;
        struct C { juce::String title, state, detail; bool good; };
        // its own notes coming back to it (counted since the plugin opened; recent: last 30 s)
        const uint32_t selfNow = proc.uiSelfHeard.load();
        if (selfBase > selfNow) selfBase = selfNow;
        const uint32_t selfHeardCount = selfNow - selfBase;
        const bool selfHeard = selfHeardCount >= 2 && proc.uiSelfHeardAgo.load() < 30.f;
        const int ch = juce::roundToInt(getParam(proc, "channel"));
        C checks[3] = {
            {"Incoming sound", audioOk ? u8("received") : u8("nothing"),
             src == 1 ? u8("Listening to MIDI: play your keyboard.")
                      : (audioOk ? u8("Level ") + juce::String(juce::roundToInt(peak)) + u8(" dB, above the threshold (") + juce::String(juce::roundToInt(gate)) + " dB)."
                                 : u8("Nothing above the threshold. Check the track input, or lower the threshold.")), audioOk},
            selfHeard ? C{u8("It hears itself"), juce::String(selfHeardCount) + u8(" of its notes came back"),
                          u8("Its synth reaches its input: put Conversations before the synth, don't send the synth back to its track, use headphones."), false}
                      : C{u8("Answers sent"), juce::String(sentLastMinute) + u8(" notes in the last minute"), u8("On channel ") + juce::String(ch) + ".", sentLastMinute > 0},
            {u8("Received by your synth"), tested ? u8("your call") : u8("to check"),
             tested ? u8("Did you hear the C4? If not, follow the steps below.") : u8("The plugin can't see your synth: play the test note."), tested},
        };
        auto r = checksR.translated(off.x, off.y);
        g.setColour(p.line);
        g.drawRect(r.toFloat(), p.lineW);
        for (int i = 0; i < 3; ++i) {
            auto row = r.removeFromTop(66);
            if (i) { g.setColour(p.hair); g.fillRect(row.getX(), row.getY(), row.getWidth(), 1); }
            row = row.reduced(12, 10);
            auto badge = row.removeFromLeft(32).removeFromTop(32);
            g.setColour(checks[i].good ? p.fg : p.signal);
            g.fillRect(badge);
            ui::drawIcon(g, checks[i].good ? "check" : "warn", badge.toFloat().reduced(6.f), checks[i].good ? p.bg : juce::Colour(0xff111111), 3.f);
            row.removeFromLeft(12);
            ui::text(g, checks[i].title + u8(" · ") + checks[i].state, row.removeFromTop(20), L.body(15.f, true), p.fg);
            ui::text(g, checks[i].detail, row, L.body(13.f), p.muted, juce::Justification::topLeft, 2);
        }
        auto t = testBtn.getBounds().translated(off.x, off.y + 54);
        if (tested) ui::text(g, u8("Test note sent on channel ") + juce::String(ch) + ".", t.withHeight(20), L.body(13.f), p.fg);
        ui::text(g, u8("Connect the output in…"), t.translated(0, 26).withHeight(22), L.body(15.f, true), p.fg);
        static const char* steps[3][3] = {
            {"On the plugin's track: Route button › Add new send to the synth track.",
             "In that send: Audio set to None, MIDI set to All › All.",
             "If the synth filters channels, use the same channel as \u201cAnswers on channel\u201d."},
            {"Live doesn't receive MIDI from a plugin: open Conversations as a standalone app.",
             "In its settings, MIDI output: IAC bus (Mac) or loopMIDI (Windows).",
             "In Live, on the synth track: MIDI From › that bus, Monitor set to In."},
            {"Options › Audio/MIDI Settings: pick the audio input and the MIDI output.",
             "Output to the Move over USB, or to a virtual bus.",
             "Use headphones so its answers don't go back into the mic."}};
        auto s = stepsR.translated(off.x, off.y);
        g.setColour(p.bg);
        g.fillRect(s);
        g.setColour(p.line);
        g.drawRect(s.toFloat(), p.lineW);
        s = s.reduced(12, 10);
        for (int i = 0; i < 3; ++i) {
            auto row = s.removeFromTop(64);
            ui::text(g, juce::String(i + 1) + ".", row.removeFromLeft(20), L.mono(13.f), p.fg, juce::Justification::topLeft);
            ui::text(g, u8(steps[settings.host][i]), row, L.body(14.f), p.fg, juce::Justification::topLeft, 3);
        }
    }

    void paintRightHeader(juce::Graphics& g, ui::Look& L, const ui::Palette& p) {
        juce::ignoreUnused(L);
        if (currentView != View::Routing) {
            g.setColour(p.line);
            g.fillRect(rightR.getX(), rightR.getY() + 48, rightR.getWidth(), (int)p.lineW);
        } else {
            g.setColour(p.line);
            g.fillRect(rightR.getX(), rightR.getY() + 56, rightR.getWidth(), (int)p.lineW);
        }
    }

public:
    void showView(View v) {
        currentView = v;
        character.setVisible(v == View::Character);
        advanced.setVisible(v == View::Advanced);
        routing.setVisible(v == View::Routing);
        simpleBtn.setVisible(v != View::Routing);
        expertBtn.setVisible(v != View::Routing);
        if (v == View::Advanced) { syncAdvancedBoxes(); layoutAdvanced(); }
        repaint();
    }

private:
    // ================================================================ footer
    juce::TextButton diagBtn{u8("Nothing coming out? Routing check")};
    uint32_t selfBase = 0;

    void buildFooter() {
        styleButton(diagBtn, "right", false, 13.5f);
        diagBtn.getProperties().set("flat", true);
        diagBtn.getProperties().set("iconRight", true);
        diagBtn.onClick = [this] { showView(View::Routing); };
        addAndMakeVisible(diagBtn);
    }

    void paintFooter(juce::Graphics& g, ui::Look& L, const ui::Palette& p) {
        auto r = juce::Rectangle<int>(0, H - kFooterH, W, kFooterH);
        g.setColour(p.panel);
        g.fillRect(r);
        g.setColour(p.line);
        g.fillRect(0, r.getY(), W, (int)p.lineW);
        r = r.reduced(14, 0);
        auto hint = [&](const juce::String& k, const juce::String& t) {
            const int kw = 10 + (int)juce::GlyphArrangement::getStringWidth(L.mono(11.5f), k);
            auto kr = r.removeFromLeft(kw).withSizeKeepingCentre(kw, 20);
            g.setColour(p.bg);
            g.fillRect(kr);
            g.setColour(p.line);
            g.drawRect(kr.toFloat(), 1.5f);
            ui::text(g, k, kr, L.mono(11.5f), p.fg, juce::Justification::centred);
            const int tw = 8 + (int)juce::GlyphArrangement::getStringWidth(L.body(13.f), t);
            ui::text(g, t, r.removeFromLeft(tw).withTrimmedLeft(6), L.body(13.f), p.muted);
            r.removeFromLeft(14);
        };
        hint("?", "help");
    }

    // ================================================================ welcome
    struct Overlay : juce::Component {
        std::function<void(juce::Graphics&)> painter;
        bool dim = false;
        void paint(juce::Graphics& g) override {
            if (dim) g.fillAll(juce::Colours::black.withAlpha(0.55f));
            if (painter) painter(g);
        }
    };
    Overlay welcome;
    // ---- "Listen first": it listens to a few seconds of silence, then of your playing, and sets
    // itself up (what you play, the pitches it listens for, the room's noise, scale, rhythm).
    // Each finding has a button to correct it.
    enum class Learn { Intro, Quiet, Play, Done };
    Learn learn = Learn::Intro;
    juce::TextButton learnMain, learnOther;
    struct Finding { juce::String label, value; std::function<void()> change; juce::String changeText; };
    std::vector<Finding> findings;
    juce::OwnedArray<juce::TextButton> findingBtns;
    double learnT0 = 0.0;
    int64_t learnFrom = 0;
    uint32_t midiBase = 0, chordsBase = 0;
    float saved[6] = {};                 // respond, source, mode, lowcut, highcut, groove: put back if you skip
    bool savedValid = false;
    std::vector<int> learnPitches;
    int learnMidi = 0, learnAudio = 0, learnChords = 0;
    juce::Rectangle<int> wMain, wList;

    void openWelcome() {
        setLearn(Learn::Intro);
        welcome.setVisible(true);
        welcome.toFront(true);
        learnMain.grabKeyboardFocus();
    }

    void buildWelcome() {
        addChildComponent(welcome);
        welcome.setTitle(u8("Listen first"));
        welcome.setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        welcome.painter = [this](juce::Graphics& g) { paintWelcome(g); };
        styleButton(learnMain, "right", true, 16.f);
        learnMain.getProperties().set("iconRight", true);
        learnMain.onClick = [this] {
            if (learn == Learn::Intro) startLearning();
            else if (learn == Learn::Quiet) setLearn(Learn::Play);
            else if (learn == Learn::Play) finishLearning();
            else closeWelcome(true);
        };
        welcome.addAndMakeVisible(learnMain);
        styleButton(learnOther, {}, false, 15.f);
        learnOther.onClick = [this] {
            if (learn == Learn::Done) startLearning();
            else closeWelcome(false);
        };
        welcome.addAndMakeVisible(learnOther);
        for (int i = 0; i < 7; ++i) {
            auto* b = findingBtns.add(new juce::TextButton(u8("Change")));
            styleButton(*b, {}, false, 13.f);
            b->onClick = [this, i] { if (i < (int)findings.size() && findings[(size_t)i].change) findings[(size_t)i].change(); };
            welcome.addChildComponent(b);
        }
        setLearn(Learn::Intro);
    }

    void setLearn(Learn l) {
        learn = l;
        learnT0 = juce::Time::getMillisecondCounterHiRes() * 0.001;
        if (l == Learn::Play) {
            midiBase = proc.uiMidiNotesIn.load();
            chordsBase = proc.uiChordsHeard.load();
            learnFrom = nowS;
            learnPitches.clear();
            learnMidi = learnAudio = learnChords = 0;
        }
        learnMain.setButtonText(l == Learn::Intro ? u8("Start listening") : l == Learn::Quiet ? u8("Skip the silence")
                              : l == Learn::Play ? u8("That's enough") : u8("Start talking"));
        learnOther.setButtonText(l == Learn::Done ? u8("Listen again") : l == Learn::Intro ? u8("Skip, set it myself") : u8("Cancel"));
        if (l != Learn::Done) findings.clear();
        layoutWelcome();
        welcome.repaint();
    }

    void startLearning() {
        if (!savedValid) {
            const char* ids[] = {"respond", "source", "mode", "lowcut", "highcut", "groove"};
            for (int i = 0; i < 6; ++i) saved[i] = getParam(proc, ids[i]);
            savedValid = true;
        }
        // listen to everything while learning, and stay quiet
        setParam(proc, "respond", 0.f);
        setParam(proc, "source", 2.f);
        setParam(proc, "mode", 0.f);
        setParam(proc, "lowcut", 50.f);
        setParam(proc, "highcut", 8000.f);
        proc.requestCalibration();
        setLearn(Learn::Quiet);
    }

    void closeWelcome(bool keep) {
        if (savedValid) {
            if (!keep) {   // put everything back
                const char* ids[] = {"respond", "source", "mode", "lowcut", "highcut", "groove"};
                for (int i = 0; i < 6; ++i) setParam(proc, ids[i], saved[i]);
            } else setParam(proc, "respond", saved[0] > 0.5f || !settings.welcomeDone ? 1.f : 0.f);
        }
        savedValid = false;
        settings.welcomeDone = true;
        settings.save();
        welcome.setVisible(false);
        respondBtn.grabKeyboardFocus();
    }

    // what it heard since you started playing (from the conversation's history)
    void collectLearning() {
        const int n = proc.timeline().read(tl.data(), (int)tl.size());
        learnPitches.clear();
        int on = 0;
        for (int i = 0; i < n; ++i) {
            const auto& e = tl[(size_t)i];
            if (e.kind == lpfd::TimelineEvent::PlayerOn && e.time >= learnFrom) { learnPitches.push_back(e.pitch); ++on; }
        }
        learnMidi = (int)(proc.uiMidiNotesIn.load() - midiBase);
        learnAudio = juce::jmax(0, on - learnMidi);
        learnChords = (int)(proc.uiChordsHeard.load() - chordsBase);
    }

    void finishLearning() {
        collectLearning();
        findings.clear();
        const int prevSource = juce::roundToInt(saved[1]);
        // what you play
        const bool midi = learnMidi >= 3, audio = learnAudio >= 3;
        const int src = midi && audio ? 2 : midi ? 1 : audio ? 0 : prevSource;
        setParam(proc, "source", (float)src);
        auto pct = [this](float q) {
            std::vector<int> v = learnPitches;
            std::sort(v.begin(), v.end());
            return v.empty() ? 60 : v[(size_t)juce::jlimit(0, (int)v.size() - 1, (int)std::lround(q * (float)(v.size() - 1)))];
        };
        auto hz = [](int m) { return 440.f * std::pow(2.f, (float)(m - 69) / 12.f); };
        const bool enough = (int)learnPitches.size() >= 5;
        const bool bright = src != 1 && enough && learnChords == 0 && pct(0.5f) > 81;   // mostly above A5: birds, whistles, high voices
        setParam(proc, "mode", bright ? 1.f : 0.f);
        if (src != 1) {
            float lo = bright ? 100.f : 55.f, hi = bright ? 10000.f : 2000.f;
            if (enough) {
                lo = bright ? juce::jlimit(80.f, 3000.f, hz(pct(0.1f)) * 0.8f) : juce::jlimit(40.f, 200.f, hz(pct(0.1f)) * 0.8f);
                hi = bright ? juce::jlimit(4000.f, 12000.f, hz(pct(0.9f)) * 1.5f) : juce::jlimit(1000.f, 4000.f, hz(pct(0.9f)) * 1.5f);
            }
            setParam(proc, "lowcut", lo);
            setParam(proc, "highcut", hi);
        }
        auto toSettings = [this] { closeWelcome(true); settings.expert = true; settings.save(); showMain(); };
        const juce::String playText = src == 1 ? u8("A MIDI keyboard") : src == 2 ? u8("Audio and a MIDI keyboard")
                                    : bright ? u8("High sounds: birds, whistles or voice") : u8("An instrument, by ear");
        findings.push_back({u8("You play"), playText, [this] { pickSource(); }, u8("Change")});
        if (src != 1) {
            const juce::String range = enough ? noteName(pct(0.1f)) + u8(" to ") + noteName(pct(0.9f)) + u8(" · listens ")
                                                    + hzText(getParam(proc, "lowcut")) + u8(" – ") + hzText(getParam(proc, "highcut"))
                                              : u8("Not enough notes yet · usual range kept");
            findings.push_back({u8("Range"), range, toSettings, u8("Change")});
            const juce::String room = proc.calibState.load() == 2 ? u8("Noise at ") + juce::String(juce::roundToInt(proc.calibNoiseDb.load())) + u8(" dB · threshold just above")
                                                                 : u8("Not measured");
            findings.push_back({u8("Room"), room, [this] { proc.requestCalibration(); welcome.repaint(); }, u8("Measure again")});
            findings.push_back({u8("Chords"), learnChords > 0 ? u8("Yes · it answers chords with chords") : u8("None heard · one line at a time"), toSettings, u8("Settings")});
        }
        findings.push_back({u8("Scale"), keyRoot >= 0 ? keyText(keyRoot, scaleType) + u8(" · it keeps listening") : u8("Still listening"), toSettings, u8("Change")});
        const float bpm = proc.uiPulseBpm.load();
        if (bpm > 0.f && getParam(proc, "groove") < 0.3f) setParam(proc, "groove", 0.5f);
        findings.push_back({u8("Rhythm"), bpm > 0.f ? u8("A pulse at ") + juce::String(juce::roundToInt(bpm)) + u8(" · it follows it") : u8("Free · no steady pulse"),
                            [this] { closeWelcome(true); settings.expert = true; settings.openCats |= 1; settings.save(); layoutAdvanced(); showMain(); }, u8("Adjust")});
        findings.push_back({u8("Answers"), u8("MIDI channel ") + juce::String(juce::roundToInt(getParam(proc, "channel"))) + u8(" · route it to a synth"),
                            [this] { closeWelcome(true); showView(View::Routing); }, u8("Check")});
        setLearn(Learn::Done);
    }

    void pickSource() {
        juce::PopupMenu m;
        m.addItem(1, u8("An instrument, by ear"));
        m.addItem(2, u8("Voice or birds (bright ear)"));
        m.addItem(3, u8("A MIDI keyboard"));
        m.addItem(4, u8("Audio and MIDI"));
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(findingBtns[0]), [this](int r) {
            if (r <= 0) return;
            setParam(proc, "source", r == 3 ? 1.f : r == 4 ? 2.f : 0.f);
            setParam(proc, "mode", r == 2 ? 1.f : 0.f);
            setParam(proc, "lowcut", r == 2 ? 100.f : 55.f);
            setParam(proc, "highcut", r == 2 ? 10000.f : 2000.f);
            if (!findings.empty())
                findings[0].value = r == 1 ? u8("An instrument, by ear") : r == 2 ? u8("High sounds: birds, whistles or voice")
                                  : r == 3 ? u8("A MIDI keyboard") : u8("Audio and a MIDI keyboard");
            welcome.repaint();
        });
    }

    // called from refresh(): moves through the steps by itself
    void tickLearning() {
        if (!welcome.isVisible()) return;
        const double t = juce::Time::getMillisecondCounterHiRes() * 0.001 - learnT0;
        if (learn == Learn::Quiet && (proc.calibState.load() == 2 || t > 6.0)) setLearn(Learn::Play);
        else if (learn == Learn::Play) {
            collectLearning();
            const int notes = (int)learnPitches.size();
            if ((t > 6.0 && notes >= 12) || t > 15.0) finishLearning();
        }
    }

    void layoutWelcome() {
        auto r = welcome.getLocalBounds().reduced(16);
        wMain = r.removeFromLeft(440);
        r.removeFromLeft(16);
        wList = r;
        auto btns = wMain.reduced(24, 22).removeFromBottom(52);
        learnMain.setBounds(btns.removeFromLeft(210));
        btns.removeFromLeft(10);
        learnOther.setBounds(btns.removeFromLeft(180));
        auto list = wList.reduced(24, 22);
        list.removeFromTop(34);
        for (int i = 0; i < findingBtns.size(); ++i) {
            auto row = list.removeFromTop(64);
            const bool show = learn == Learn::Done && i < (int)findings.size();
            findingBtns[i]->setVisible(show);
            if (show) {
                findingBtns[i]->setButtonText(findings[(size_t)i].changeText);
                findingBtns[i]->setTitle(findings[(size_t)i].changeText + ": " + findings[(size_t)i].label);
                findingBtns[i]->setBounds(row.removeFromRight(130).withSizeKeepingCentre(130, 44));
            }
        }
    }

    void paintWelcome(juce::Graphics& g) {
        auto& L = lookOf(*this);
        const auto& p = L.pal();
        g.fillAll(p.bg);
        panel(g, p, wMain);
        panel(g, p, wList);
        auto r = wMain.reduced(24, 22);
        const double t = juce::Time::getMillisecondCounterHiRes() * 0.001 - learnT0;
        juce::String title, text, step;
        float prog = 0.f;
        if (learn == Learn::Intro) {
            title = u8("Play for a few seconds. It sets itself up.");
            text = u8("First 3 seconds of silence, to learn your room. Then play anything: a phrase, chords, the birds outside. It finds what you play, your range, your scale and your rhythm. You correct only what's wrong.");
        } else if (learn == Learn::Quiet) {
            title = u8("Quiet, please.");
            text = u8("It is listening to your room's noise.");
            step = "1 / 2  SILENCE";
            prog = proc.calibProgress.load();
        } else if (learn == Learn::Play) {
            title = u8("Now play.");
            text = u8("Anything you like, the way you'll play with it. It stops by itself after a dozen notes (15 s at most).");
            step = "2 / 2  LISTENING";
            prog = (float)juce::jlimit(0.0, 1.0, juce::jmax(t / 15.0, (double)learnPitches.size() / 12.0 * juce::jmin(1.0, t / 6.0)));
        } else {
            title = u8("Here is what it heard.");
            text = u8("Everything is set. If something is wrong, change it on the right. You can listen again any time (“Listens to”, at the top).");
        }
        ui::text(g, title, r.removeFromTop(84), L.mono(24.f), p.fg, juce::Justification::topLeft, 2);
        ui::text(g, text, r.removeFromTop(110), L.body(15.f), p.muted, juce::Justification::topLeft, 5);
        if (step.isNotEmpty()) {
            ui::text(g, step, r.removeFromTop(22), L.mono(12.f), p.signalText);
            auto bar = r.removeFromTop(12);
            g.setColour(p.line);
            g.fillRect(bar);
            g.setColour(p.signal);
            g.fillRect(bar.withWidth(juce::roundToInt((float)bar.getWidth() * prog)));
            r.removeFromTop(18);
            // the input level, live
            auto lv = r.removeFromTop(60);
            const float l01 = juce::jlimit(0.f, 1.f, (level + 70.f) / 70.f);
            g.setColour(p.fg);
            g.fillRect(lv.removeFromBottom(juce::jmax(2, juce::roundToInt(60.f * l01))).withWidth(18));
            if (learn == Learn::Play)
                ui::text(g, juce::String((int)learnPitches.size()) + u8(" notes heard"), juce::Rectangle<int>(wMain.getX() + 60, lv.getBottom() - 22, 300, 22),
                         L.body(14.f), p.fg);
        }
        ui::text(g, u8("Everything happens on your computer. No sound goes to the internet."),
                 juce::Rectangle<int>(wMain.getX() + 24, wMain.getBottom() - 22 - 52 - 40, wMain.getWidth() - 48, 34), L.body(12.5f), p.muted,
                 juce::Justification::bottomLeft, 2);

        // findings
        auto list = wList.reduced(24, 22);
        ui::text(g, learn == Learn::Done ? u8("WHAT IT HEARD") : u8("WHAT IT WILL LISTEN FOR"), list.removeFromTop(34), L.mono(13.f), p.muted);
        if (learn == Learn::Done) {
            for (auto& f : findings) {
                auto row = list.removeFromTop(64);
                g.setColour(p.line);
                g.fillRect(row.getX(), row.getBottom() - (int)p.lineW, row.getWidth(), (int)p.lineW);
                ui::text(g, f.label, row.removeFromLeft(110), L.body(14.f), p.muted);
                row.removeFromRight(140);
                ui::text(g, f.value, row, L.body(16.f, true), p.fg, juce::Justification::centredLeft, 2);
            }
        } else {
            const char* items[][2] = {{"You play", "an instrument, a voice, birds, a MIDI keyboard"}, {"Range", "the pitches it should listen for"},
                                      {"Room", "the noise it should ignore"}, {"Chords", "whether you play several notes at once"},
                                      {"Scale", "the notes you use"}, {"Rhythm", "a steady pulse, or free time"},
                                      {"Answers", "where its notes go"}};
            for (auto& it : items) {
                auto row = list.removeFromTop(64);
                g.setColour(p.line);
                g.fillRect(row.getX(), row.getBottom() - (int)p.lineW, row.getWidth(), (int)p.lineW);
                ui::text(g, u8(it[0]), row.removeFromLeft(110), L.body(14.f), p.muted);
                ui::text(g, u8(it[1]), row, L.body(15.f), p.muted.withAlpha(0.8f), juce::Justification::centredLeft, 2);
            }
        }
    }

    // ================================================================ dialogs (help, display)
    Overlay help, display;
    juce::OwnedArray<juce::Component> helpItems;
    juce::TextButton helpClose, displayClose, helpWelcome{u8("Run the guided setup again")}, helpDiag{u8("Routing check")};
    juce::OwnedArray<juce::TextButton> themeBtns, sizeBtns;
    juce::OwnedArray<juce::ToggleButton> displayToggles;
    juce::Rectangle<int> dialogR;
    juce::Component* lastFocusBeforeDialog = nullptr;

    void openDialog(Overlay& o) {
        lastFocusBeforeDialog = juce::Component::getCurrentlyFocusedComponent();
        o.setVisible(true);
        o.toFront(true);
        (&o == &help ? helpClose : displayClose).grabKeyboardFocus();
    }
    void closeDialog(Overlay& o) {
        o.setVisible(false);
        if (lastFocusBeforeDialog != nullptr && isParentOf(lastFocusBeforeDialog) && lastFocusBeforeDialog->isShowing())
            lastFocusBeforeDialog->grabKeyboardFocus();
    }

    void dialogFrame(juce::Graphics& g, const juce::String& title, const juce::String& sub) {
        auto& L = lookOf(*this);
        const auto& p = L.pal();
        g.setColour(p.panel);
        g.fillRect(dialogR);
        g.setColour(p.line);
        g.fillRect(dialogR.getX(), 0, (int)p.lineW, H);
        auto r = dialogR.reduced(22, 16);
        ui::text(g, title, r.removeFromTop(28), L.mono(18.f), p.fg);
        ui::text(g, sub, r.removeFromTop(20), L.body(13.f), p.muted);
        g.setColour(p.line);
        g.fillRect(dialogR.getX(), 72, dialogR.getWidth(), (int)p.lineW);
    }

    void buildHelp() {
        addChildComponent(help);
        help.setTitle("Help");
        help.setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        help.painter = [this](juce::Graphics& g) { paintHelp(g); };
        styleButton(helpClose, "close");
        helpClose.setTitle("Close help");
        helpClose.onClick = [this] { closeDialog(help); };
        help.addAndMakeVisible(helpClose);
        styleButton(helpWelcome, "right", false, 14.f);
        helpWelcome.onClick = [this] { closeDialog(help); openWelcome(); };
        help.addAndMakeVisible(helpWelcome);
        styleButton(helpDiag, "right", false, 14.f);
        helpDiag.onClick = [this] { closeDialog(help); showView(View::Routing); };
        help.addAndMakeVisible(helpDiag);
    }

    void layoutDialog(Overlay& o, juce::OwnedArray<juce::Component>&) {
        dialogR = juce::Rectangle<int>(W - 460, 0, 460, H);
        (&o == &help ? helpClose : displayClose).setBounds(W - 22 - 44, 14, 44, 44);
        if (&o == &help) {
            helpWelcome.setBounds(dialogR.getX() + 22, H - 22 - 104, dialogR.getWidth() - 44, 48);
            helpDiag.setBounds(dialogR.getX() + 22, H - 22 - 48, dialogR.getWidth() - 44, 48);
        }
    }

    void paintHelp(juce::Graphics& g) {
        auto& L = lookOf(*this);
        const auto& p = L.pal();
        g.fillAll(juce::Colours::black.withAlpha(0.55f));
        dialogFrame(g, "HELP", u8("How it plays with you"));
        auto r = dialogR.reduced(22, 0).withTrimmedTop(90);
        const char* pts[5][2] = {
            {"It listens", "It remembers your notes, rhythms and dynamics, and recognises the scale, the chord and the pulse of your playing."},
            {"It waits its turn", "\u201cWhen does it answer?\u201d sets how many notes or how much silence it waits for. At the far left, it plays along with you."},
            {"It follows your rhythm", "Not the song's tempo: yours. On your pulse it answers your bars with your patterns (\u201cWhen does it answer?\u201d › Adjust)."},
            {"It answers in MIDI", "It develops a motif of yours, phrased like you (legato, gliding, detached), and ends somewhere stable. With chords, if you want. The sound comes from the synth on its output."},
            {"The conversation", "You and It blocks for the last 12 seconds, with the reason for each answer. Thicker notes are louder."}};
        for (auto& pt : pts) {
            auto row = r.removeFromTop(72);
            ui::text(g, u8(pt[0]), row.removeFromTop(22), L.body(15.5f, true), p.fg);
            ui::text(g, u8(pt[1]), row, L.body(14.f), p.fg, juce::Justification::topLeft, 3);
        }
        r.removeFromTop(6);
        ui::text(g, "Keyboard", r.removeFromTop(24), L.body(15.5f, true), p.fg);
        paintShortcuts(g, r.removeFromTop(3 * 30));
    }

    void paintShortcuts(juce::Graphics& g, juce::Rectangle<int> r) {
        auto& L = lookOf(*this);
        const auto& p = L.pal();
        // the one shortcut, and the usual keys to get around without a mouse
        const char* keys[6][2] = {{"?", "Help"}, {"Esc", "Close, go back"}, {"Tab", "Next control"}, {"Shift+Tab", "Previous control"},
                                  {"← →", "Adjust"}, {"Del", "Back to default"}};
        g.setColour(p.hair);
        g.drawRect(r.toFloat(), 1.5f);
        const int cw = r.getWidth() / 2, rh = r.getHeight() / 3;
        for (int i = 0; i < 6; ++i) {
            auto c = juce::Rectangle<int>(r.getX() + (i % 2) * cw, r.getY() + (i / 2) * rh, cw, rh).reduced(8, 4);
            const int kw = 10 + (int)juce::GlyphArrangement::getStringWidth(L.mono(11.5f), u8(keys[i][0]));
            auto keyCol = c.removeFromLeft(72);
            auto k = keyCol.withWidth(kw).withSizeKeepingCentre(kw, 20).withX(keyCol.getX());
            g.setColour(p.line);
            g.drawRect(k.toFloat(), 1.5f);
            ui::text(g, u8(keys[i][0]), k, L.mono(11.5f), p.fg, juce::Justification::centred);
            ui::text(g, u8(keys[i][1]), c, L.body(13.5f), p.fg);
        }
    }

    void buildDisplay() {
        addChildComponent(display);
        display.setTitle(u8("Display and accessibility"));
        display.setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        display.painter = [this](juce::Graphics& g) { paintDisplay(g); };
        styleButton(displayClose, "close");
        displayClose.setTitle(u8("Close display settings"));
        displayClose.onClick = [this] { closeDialog(display); };
        display.addAndMakeVisible(displayClose);
        const char* themes[] = {"Paper", "Ink", "Max contrast"};
        for (int i = 0; i < 3; ++i) {
            auto* b = themeBtns.add(new juce::TextButton(themes[i]));
            styleButton(*b, {}, false, 14.f);
            b->setRadioGroupId(5400);
            b->setDescription(u8("Theme"));
            b->onClick = [this, i] { settings.theme = (ui::Theme)i; settings.save(); };
            display.addAndMakeVisible(b);
        }
        const char* sizes[] = {"100 %", "125 %", "150 %"};
        for (int i = 0; i < 3; ++i) {
            auto* b = sizeBtns.add(new juce::TextButton(sizes[i]));
            styleButton(*b, {}, false, 14.f);
            b->setRadioGroupId(5401);
            b->setDescription(u8("Text size: the window grows with the text."));
            b->onClick = [this, i] { editor.applyScale(1.f + 0.25f * (float)i); };
            display.addAndMakeVisible(b);
        }
        const char* toggles[4][2] = {
            {"Announce what it does", "Your screen reader says \u201clistening\u201d, \u201canswering\u201d, and the scale or chord when they change."},
            {"Visual signal when it answers", "A steady orange frame around the plugin while it answers, visible from afar, no flashing."},
            {"Reduce motion", "The conversation moves in steps instead of scrolling."},
            {"Shapes as well as colours", "You \u25a0 and it \u25c6 differ by shape too, not only by colour."}};
        for (int i = 0; i < 4; ++i) {
            auto* t = displayToggles.add(new juce::ToggleButton(u8(toggles[i][0])));
            t->getProperties().set("desc", u8(toggles[i][1]));
            t->getProperties().set("topAlign", true);
            t->setDescription(u8(toggles[i][1]));
            t->onClick = [this, i, t] {
                const bool v = t->getToggleState();
                if (i == 0) settings.speak = v; else if (i == 1) settings.flash = v; else if (i == 2) settings.reduceMotion = v; else settings.shapes = v;
                settings.save();
            };
            display.addAndMakeVisible(t);
        }
        syncDisplay();
    }

public:
    void syncDisplay() {
        for (int i = 0; i < themeBtns.size(); ++i) themeBtns[i]->setToggleState(i == (int)settings.theme, juce::dontSendNotification);
        const int si = juce::jlimit(0, 2, juce::roundToInt((settings.scale - 1.f) / 0.25f));
        const bool exact = std::abs(settings.scale - (1.f + 0.25f * si)) < 0.02f;
        for (int i = 0; i < sizeBtns.size(); ++i) sizeBtns[i]->setToggleState(exact && i == si, juce::dontSendNotification);
        const bool vals[] = {settings.speak, settings.flash, settings.reduceMotion, settings.shapes};
        for (int i = 0; i < displayToggles.size(); ++i) displayToggles[i]->setToggleState(vals[i], juce::dontSendNotification);
        repaint();
    }

private:
    void layoutDisplay() {
        displayClose.setBounds(W - 22 - 44, 14, 44, 44);
        auto r = juce::Rectangle<int>(W - 460, 0, 460, H).reduced(22, 0).withTrimmedTop(84);
        r.removeFromTop(28);
        auto row = r.removeFromTop(48);
        auto lay3 = [](juce::OwnedArray<juce::TextButton>& bs, juce::Rectangle<int> rr) {
            const int bw = (rr.getWidth() + 4) / 3;
            for (int i = 0; i < 3; ++i)
                bs[i]->setBounds(rr.getX() + i * (bw - 2), rr.getY(), i == 2 ? rr.getRight() - (rr.getX() + i * (bw - 2)) : bw, rr.getHeight());
        };
        lay3(themeBtns, row);
        r.removeFromTop(16 + 28);
        lay3(sizeBtns, r.removeFromTop(48));
        r.removeFromTop(26 + 26);
        for (auto* t : displayToggles) { t->setBounds(r.removeFromTop(64)); r.removeFromTop(6); }
    }

    void paintDisplay(juce::Graphics& g) {
        auto& L = lookOf(*this);
        const auto& p = L.pal();
        g.fillAll(juce::Colours::black.withAlpha(0.55f));
        dialogFrame(g, u8("DISPLAY AND ACCESSIBILITY"), u8("Kept for all your projects"));
        auto r = dialogR.reduced(22, 0).withTrimmedTop(84);
        ui::text(g, u8("Theme"), r.removeFromTop(28), L.body(15.5f, true), p.fg);
        r.removeFromTop(48 + 16);
        ui::text(g, "Text size", r.removeFromTop(28), L.body(15.5f, true), p.fg);
        r.removeFromTop(48);
        ui::text(g, u8("The window grows with the text: nothing gets cut off."), r.removeFromTop(26), L.body(13.f), p.muted);
        ui::text(g, "Seeing and hearing", r.removeFromTop(26), L.body(15.5f, true), p.fg);
        r.removeFromTop(4 * 70);
        r.removeFromTop(8);
        ui::text(g, "Keyboard", r.removeFromTop(24), L.body(15.5f, true), p.fg);
        paintShortcuts(g, r.removeFromTop(3 * 30));
    }

    // ================================================================ live repaint + announcements
    int lastPhase = -1, lastKeyRoot = -2, lastScale = -1, lastChordRoot = -2, lastChord = -1;
    double lastAnnounce = 0.0, harmonyChangedAt = 0.0;
    bool harmonyPending = false;

    bool lastAnswering = false;
    int liveTick = 0;
    void repaintLive() {
        ++liveTick;
        repaint(statusR);
        repaint(hearingR);
        if (timelineDirty) repaint(timelineR);
        if (routing.isVisible() && liveTick % 8 == 0) rightPainter.repaint();
        if (character.isVisible() && liveTick % 15 == 0) for (auto* q : charSliders) q->repaint();
        if (welcome.isVisible()) welcome.repaint();
        if (answeringNow != lastAnswering) { lastAnswering = answeringNow; repaint(); }
        if (advanced.isVisible() && liveTick % 15 == 0) {
            syncAdvancedBoxes();
            if (advSignatureNow() != advSignature) layoutAdvanced();   // what applies changed
            if (loudRange) loudRange->setDimmed(getParam(proc, "velauto") > 0.5f);
            for (auto* q : advSliders) q->repaint();
            if (scaleKeys) scaleKeys->repaint();
        }
    }

    void announce() {
        const double t = juce::Time::getMillisecondCounterHiRes() * 0.001;
        const auto st = statusText();
        setTitle(u8("Conversations. ") + st.text);
        if (!settings.speak) { lastPhase = phase; return; }
        if (phase != lastPhase && t - lastAnnounce > 1.0) {
            const juce::String w = phase == (int)lpfd::Engine::Phase::Answering ? u8("Answering")
                                 : phase == (int)lpfd::Engine::Phase::Listening ? u8("Listening")
                                 : phase == (int)lpfd::Engine::Phase::Waiting ? u8("Waiting") : juce::String();
            if (w.isNotEmpty()) juce::AccessibilityHandler::postAnnouncement(w, juce::AccessibilityHandler::AnnouncementPriority::low);
            lastAnnounce = t;
            lastPhase = phase;
        }
        if (keyRoot != lastKeyRoot || scaleType != lastScale || chordRoot != lastChordRoot || chordType != lastChord) {
            lastKeyRoot = keyRoot; lastScale = scaleType; lastChordRoot = chordRoot; lastChord = chordType;
            harmonyChangedAt = t;
            harmonyPending = true;
        }
        if (harmonyPending && t - harmonyChangedAt > 2.0 && keyRoot >= 0) {
            harmonyPending = false;
            juce::AccessibilityHandler::postAnnouncement(u8("Scale ") + keyText(keyRoot, scaleType) + u8(", chord ") + chordText(chordRoot, chordType),
                                                         juce::AccessibilityHandler::AnnouncementPriority::low);
        }
    }

    // ================================================================ state
    struct RightPainter : juce::Component {
        Content* c = nullptr;
        void paint(juce::Graphics& g) override {
            g.setOrigin(-getX(), -getY());
            c->paintRight(g);
        }
    } rightPainter;

public:
    void paintRight(juce::Graphics& g) {
        auto& L = lookOf(*this);
        paintRightHeader(g, L, L.pal());
        paintRouting(g, L, L.pal());
    }

private:
    DialogueProcessor& proc;
    ui::DisplaySettings& settings;
    DialogueEditor& editor;
    bool keyboardMode = false;
    int phase = 0, heard = 0, needed = 1, memSize = 0, keyRoot = -1, scaleType = 0, chordRoot = -1, chordType = 0;
    float waitProg = 0.f, waitRemain = 0.f, silenceWait = 1.f, level = -120.f, peak = -120.f, pitch = 0.f;
    bool hearing = false, answeringNow = false;
    int64_t nowS = 0;
    double sr = 44100.0;
    int sentLastMinute = 0;

    friend class DialogueEditor;
};

// =====================================================================================
DialogueEditor::DialogueEditor(DialogueProcessor& p) : AudioProcessorEditor(&p), proc(p) {
    look.setPalette(ui::palette(settings->theme));
    setLookAndFeel(&look);
    content = std::make_unique<Content>(proc, *settings, *this, look);
    addAndMakeVisible(*content);

    setWantsKeyboardFocus(true);
    const float startScale = settings->scale;
    constructing = true;
    setResizable(true, true);
    setResizeLimits((int)(kW * 0.75f), (int)(kH * 0.75f), kW * 2, kH * 2);
    if (auto* c = getConstrainer()) c->setFixedAspectRatio((double)kW / (double)kH);
    setSize(juce::roundToInt(kW * startScale), juce::roundToInt(kH * startScale));
    constructing = false;
    juce::Desktop::getInstance().addFocusChangeListener(this);
    settings->addChangeListener(this);
    startTimerHz(30);
}

DialogueEditor::~DialogueEditor() {
    settings->removeChangeListener(this);
    juce::Desktop::getInstance().removeFocusChangeListener(this);
    content.reset();
    setLookAndFeel(nullptr);
}

void DialogueEditor::applyScale(float s) {
    settings->scale = s;
    settings->save();
    setSize(juce::roundToInt(kW * s), juce::roundToInt(kH * s));
}

void DialogueEditor::resized() {
    if (!content) return;
    const float s = (float)getWidth() / (float)kW;
    content->setTransform(juce::AffineTransform::scale(s));
    content->setBounds(0, 0, kW, kH);
    if (!constructing && std::abs(s - settings->scale) > 0.01f) {
        settings->scale = s;
        content->syncDisplay();
    }
}

void DialogueEditor::paint(juce::Graphics& g) { g.fillAll(look.pal().bg); }

bool DialogueEditor::keyPressed(const juce::KeyPress& k) {
    content->setKeyboardMode(true);
    if (content->shortcut(k)) return true;
    return false;
}

void DialogueEditor::timerCallback() {
    ++tick;
    content->refresh(tick % 8 == 0);
}

void DialogueEditor::globalFocusChanged(juce::Component*) {
    if (!juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()) content->setKeyboardMode(true);
    content->repaint();
}

void DialogueEditor::changeListenerCallback(juce::ChangeBroadcaster*) {
    content->applyTheme();
    content->syncDisplay();
    look.setPalette(ui::palette(settings->theme));
    repaint();
}
