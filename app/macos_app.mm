#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "stdafx.h"
#include "FamiTracker.h"
#include "FamiTrackerDoc.h"
#include "SoundGen.h"
#include "Settings.h"
#include "ColorScheme.h"
#include "TrackerChannel.h"
#include "Instrument.h"
#include "Sequence.h"
#include "DSample.h"
#include "FFT/Fft.h"
#include "PlatformHost.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;

// ============================================================================
// Pure C++ / Cocoa Helpers
// ============================================================================
namespace {

NSString *NSStringFromLegacy(const char *s) {
    if (!s || !*s) return @"";
    NSString *utf8 = [NSString stringWithUTF8String:s];
    if (utf8) return utf8;
    NSString *latin = [[NSString alloc] initWithBytes:s
                                               length:std::strlen(s)
                                             encoding:NSWindowsCP1252StringEncoding];
    return latin ? latin : @"";
}

NSColor *ColorFromCOLORREF(COLORREF c, CGFloat alpha = 1.0) {
    return [NSColor colorWithSRGBRed:GetRValue(c) / 255.0
                               green:GetGValue(c) / 255.0
                                blue:GetBValue(c) / 255.0
                               alpha:alpha];
}

const char *ChipDisplayName(unsigned char chip) {
    switch (chip) {
        case SNDCHIP_NONE: return "2A03";
        case SNDCHIP_VRC6: return "VRC6";
        case SNDCHIP_VRC7: return "VRC7";
        case SNDCHIP_FDS:  return "FDS";
        case SNDCHIP_MMC5: return "MMC5";
        case SNDCHIP_N163: return "N163";
        case SNDCHIP_S5B:  return "S5B";
        default:           return "EXP";
    }
}

const char *InstTypeName(int type) {
    switch (type) {
        case INST_2A03: return "2A03";
        case INST_VRC6: return "VRC6";
        case INST_VRC7: return "VRC7";
        case INST_FDS:  return "FDS";
        case INST_N163: return "N163";
        case INST_S5B:  return "S5B";
        default:        return "NONE";
    }
}

const char *NoteNameSharp(int note) {
    static const char *NAMES[] = {
        "...", "C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"
    };
    return (note >= 1 && note <= 12) ? NAMES[note] : "...";
}

void FormatNoteCell(const stChanNote &cell, bool isNoise, char out[8]) {
    if (cell.Note == NONE) {
        std::strcpy(out, "...");
    } else if (cell.Note == HALT) {
        std::strcpy(out, "---");
    } else if (cell.Note == RELEASE) {
        std::strcpy(out, "===");
    } else if (isNoise) {
        int val = (cell.Octave * 12 + (cell.Note - 1)) & 0x0F;
        std::snprintf(out, 8, "%X-#", val);
    } else {
        std::snprintf(out, 8, "%s%d", NoteNameSharp(cell.Note), cell.Octave);
    }
}

char EffectChar(unsigned char effNum) {
    if (effNum == EF_NONE || effNum >= EF_COUNT) return '.';
    char ch = EFF_CHAR[effNum - 1];
    return ch ? ch : '?';
}

struct DemoSongEntry {
    std::string name;
    std::string path;
    std::string chip;
};

std::vector<DemoSongEntry> DiscoverDemoSongs() {
    std::vector<DemoSongEntry> songs;
    std::vector<fs::path> candidates;

    NSString *resPath = [[NSBundle mainBundle] resourcePath];
    if (resPath) {
        candidates.push_back(fs::path([resPath UTF8String]) / "Demo songs");
    }
#ifdef FT_DEFAULT_DEMO_DIR
    candidates.push_back(fs::path(FT_DEFAULT_DEMO_DIR));
#endif
    candidates.push_back(fs::current_path() / "binary" / "Demo songs");

    fs::path chosen;
    for (const auto &c : candidates) {
        std::error_code ec;
        if (fs::exists(c, ec) && fs::is_directory(c, ec)) {
            chosen = c;
            break;
        }
    }
    if (chosen.empty()) return songs;

    std::error_code ec;
    for (const auto &entry : fs::directory_iterator(chosen, ec)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() == ".ftm") {
            std::string stem = entry.path().stem().string();
            std::string chip = "2A03";
            size_t us = stem.find('_');
            if (us != std::string::npos) chip = stem.substr(0, us);
            songs.push_back({ stem, entry.path().string(), chip });
        }
    }
    std::sort(songs.begin(), songs.end(), [](const DemoSongEntry &a, const DemoSongEntry &b) {
        return a.name < b.name;
    });
    return songs;
}

const COLOR_SCHEME &SchemeForIndex(int idx) {
    if (idx == 0) return DEFAULT_COLOR_SCHEME;
    if (idx == 1) return MONOCHROME_COLOR_SCHEME;
    return RENOISE_COLOR_SCHEME;
}

} // namespace

// ============================================================================
// Forward Declarations
// ============================================================================
@class FTAppDelegate;

// ============================================================================
// Native CoreGraphics Audio Visualizer (Oscilloscope & FFT Spectrum)
// ============================================================================
@interface FTVisualizerView : NSView {
    FamiTrackerHost *_host;
    int _mode; // 0 = scope, 1 = FFT
    std::unique_ptr<Fft> _fft;
    std::array<float, 32> _peaks;
}
- (instancetype)initWithFrame:(NSRect)frame host:(FamiTrackerHost *)host;
@end

@implementation FTVisualizerView

- (instancetype)initWithFrame:(NSRect)frame host:(FamiTrackerHost *)host {
    self = [super initWithFrame:frame];
    if (self) {
        _host = host;
        _mode = 0;
        _peaks.fill(0.0f);
        self.toolTip = @"Click to switch between Oscilloscope and FFT Spectrum";
    }
    return self;
}

- (void)mouseDown:(NSEvent *)event {
    (void)event;
    _mode = (_mode + 1) % 2;
    [self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = self.bounds;
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];

    // Rounded dark bezel
    NSBezierPath *bg = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(b, 0.5, 0.5) xRadius:6 yRadius:6];
    [[NSColor colorWithSRGBRed:0.06 green:0.07 blue:0.10 alpha:1.0] setFill];
    [bg fill];
    [[NSColor colorWithWhite:1.0 alpha:0.14] setStroke];
    bg.lineWidth = 1.0;
    [bg stroke];

    CVisualizerWnd *vis = _host ? _host->GetVisualizer() : nullptr;
    if (!vis) return;

    CGFloat w = b.size.width;
    CGFloat h = b.size.height;

    if (_mode == 0) {
        // Oscilloscope
        CGFloat midY = h * 0.5;
        CGContextSetRGBStrokeColor(ctx, 0.25, 0.30, 0.38, 0.7);
        CGContextSetLineWidth(ctx, 1.0);
        CGContextMoveToPoint(ctx, 4, midY);
        CGContextAddLineToPoint(ctx, w - 4, midY);
        CGContextStrokePath(ctx);

        constexpr size_t N = 512;
        short samples[N];
        size_t got = vis->CopyRecentSamples(samples, N);
        if (got >= 2) {
            size_t start = 0;
            for (size_t i = 1; i < got / 2; ++i) {
                if (samples[i - 1] < 0 && samples[i] >= 0) {
                    start = i;
                    break;
                }
            }
            size_t drawCount = std::min<size_t>(220, got - start);
            CGFloat dx = (w - 8.0) / static_cast<CGFloat>(drawCount - 1);
            CGFloat scale = (h * 0.42) / 32768.0;

            CGContextSetRGBStrokeColor(ctx, 0.32, 0.94, 0.58, 1.0);
            CGContextSetLineWidth(ctx, 1.4);
            CGContextBeginPath(ctx);
            for (size_t i = 0; i < drawCount; ++i) {
                CGFloat x = 4.0 + i * dx;
                CGFloat y = midY + samples[start + i] * scale;
                if (i == 0) CGContextMoveToPoint(ctx, x, y);
                else CGContextAddLineToPoint(ctx, x, y);
            }
            CGContextStrokePath(ctx);
        }
    } else {
        // FFT Spectrum
        constexpr int FFT_PTS = 512;
        if (!_fft) {
            _fft = std::make_unique<Fft>(FFT_PTS, vis->GetSampleRate());
        }
        short samples[FFT_PTS];
        size_t got = vis->CopyRecentSamples(samples, FFT_PTS);
        if (got == FFT_PTS) {
            short windowed[FFT_PTS];
            for (int i = 0; i < FFT_PTS; ++i) {
                double win = 0.5 * (1.0 - std::cos(2.0 * 3.141592653589793 * i / (FFT_PTS - 1)));
                windowed[i] = static_cast<short>(samples[i] * win);
            }
            _fft->CopyIn(FFT_PTS, windowed);
            _fft->Transform();

            constexpr int BARS = 32;
            CGFloat barW = (w - 8.0) / BARS;
            for (int i = 0; i < BARS; ++i) {
                int b0 = 1 + i * 4;
                int b1 = std::min(FFT_PTS / 2, b0 + 4);
                double mag = 0.0;
                for (int k = b0; k < b1; ++k) {
                    mag = std::max(mag, _fft->GetIntensity(k));
                }
                float norm = static_cast<float>(std::log10(1.0 + mag * 0.015) / 2.6);
                norm = std::clamp(norm, 0.0f, 1.0f);
                _peaks[i] = std::max(norm, _peaks[i] * 0.86f);
                CGFloat bh = _peaks[i] * (h - 8.0);
                CGRect r = CGRectMake(4.0 + i * barW, 4.0, std::max<CGFloat>(1.5, barW - 1.5), bh);
                CGContextSetRGBFillColor(ctx, 0.25 + 0.7 * _peaks[i], 0.88 - 0.25 * _peaks[i], 0.55, 1.0);
                CGContextFillRect(ctx, r);
            }
        }
    }

    NSDictionary *attrs = @{
        NSFontAttributeName: [NSFont monospacedSystemFontOfSize:9.0 weight:NSFontWeightMedium],
        NSForegroundColorAttributeName: [NSColor colorWithWhite:1.0 alpha:0.45]
    };
    [(_mode == 0 ? @"SCOPE" : @"FFT") drawAtPoint:NSMakePoint(6, h - 14) withAttributes:attrs];
}

@end

// ============================================================================
// Native CoreGraphics Sequence / Waveform Graph View for Instrument Inspector
// ============================================================================
@interface FTGraphPlotView : NSView {
    std::vector<float> _values;
    float _minVal;
    float _maxVal;
    BOOL _lineMode;
    NSString *_title;
}
- (void)setTitle:(NSString *)title values:(const std::vector<float> &)vals minVal:(float)minV maxVal:(float)maxV lineMode:(BOOL)lineMode;
@end

@implementation FTGraphPlotView

- (void)setTitle:(NSString *)title values:(const std::vector<float> &)vals minVal:(float)minV maxVal:(float)maxV lineMode:(BOOL)lineMode {
    _title = [title copy];
    _values = vals;
    _minVal = minV;
    _maxVal = maxV;
    _lineMode = lineMode;
    [self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = self.bounds;
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];

    NSBezierPath *bg = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(b, 0.5, 0.5) xRadius:4 yRadius:4];
    [[NSColor colorWithSRGBRed:0.10 green:0.11 blue:0.14 alpha:1.0] setFill];
    [bg fill];
    [[NSColor separatorColor] setStroke];
    [bg stroke];

    if (_title) {
        NSDictionary *attrs = @{
            NSFontAttributeName: [NSFont systemFontOfSize:10.0 weight:NSFontWeightMedium],
            NSForegroundColorAttributeName: [NSColor secondaryLabelColor]
        };
        [_title drawAtPoint:NSMakePoint(6, b.size.height - 15) withAttributes:attrs];
    }

    if (_values.empty()) return;

    CGFloat padL = 6, padR = 6, padB = 5, padT = 18;
    CGFloat pw = b.size.width - padL - padR;
    CGFloat ph = b.size.height - padB - padT;
    if (pw <= 4 || ph <= 4) return;

    float range = std::max(0.001f, _maxVal - _minVal);
    size_t n = _values.size();

    if (_lineMode && n >= 2) {
        CGContextSetRGBStrokeColor(ctx, 0.35, 0.85, 1.0, 1.0);
        CGContextSetLineWidth(ctx, 1.5);
        CGContextBeginPath(ctx);
        for (size_t i = 0; i < n; ++i) {
            CGFloat x = padL + (pw * i) / static_cast<CGFloat>(n - 1);
            float t = std::clamp((_values[i] - _minVal) / range, 0.0f, 1.0f);
            CGFloat y = padB + ph * t;
            if (i == 0) CGContextMoveToPoint(ctx, x, y);
            else CGContextAddLineToPoint(ctx, x, y);
        }
        CGContextStrokePath(ctx);
    } else {
        CGFloat barW = pw / static_cast<CGFloat>(n);
        CGFloat zeroT = std::clamp((0.0f - _minVal) / range, 0.0f, 1.0f);
        CGFloat zeroY = padB + ph * zeroT;

        CGContextSetRGBStrokeColor(ctx, 1.0, 1.0, 1.0, 0.15);
        CGContextMoveToPoint(ctx, padL, zeroY);
        CGContextAddLineToPoint(ctx, padL + pw, zeroY);
        CGContextStrokePath(ctx);

        CGContextSetRGBFillColor(ctx, 0.30, 0.78, 0.56, 0.92);
        for (size_t i = 0; i < n; ++i) {
            float t = std::clamp((_values[i] - _minVal) / range, 0.0f, 1.0f);
            CGFloat y = padB + ph * t;
            CGFloat y0 = std::min(zeroY, y);
            CGFloat bh = std::max<CGFloat>(1.5, std::fabs(y - zeroY));
            CGRect r = CGRectMake(padL + i * barW, y0, std::max<CGFloat>(1.0, barW - 1.0), bh);
            CGContextFillRect(ctx, r);
        }
    }
}

@end

// ============================================================================
// Native CoreGraphics Retina Pattern Header View (Channel Names, VU, Mute/Solo)
// ============================================================================
static constexpr CGFloat kRowNumColWidth = 44.0;
static constexpr CGFloat kPatternRowHeight = 18.0;

static CGFloat ChannelColumnWidth(CFamiTrackerDoc *doc, int track, int chan) {
    int effCols = doc ? (doc->GetEffColumns(track, chan) + 1) : 1;
    return 104.0 + (effCols - 1) * 34.0;
}

@interface FTPatternHeaderView : NSView {
    FamiTrackerHost *_host;
    int _viewFrame;
    CGFloat _scrollX;
}
@property (nonatomic, assign) int viewFrame;
@property (nonatomic, assign) CGFloat scrollX;
- (instancetype)initWithFrame:(NSRect)frame host:(FamiTrackerHost *)host;
@end

@implementation FTPatternHeaderView
@synthesize viewFrame = _viewFrame;
@synthesize scrollX = _scrollX;

- (instancetype)initWithFrame:(NSRect)frame host:(FamiTrackerHost *)host {
    self = [super initWithFrame:frame];
    if (self) {
        _host = host;
    }
    return self;
}

- (BOOL)isFlipped { return YES; }

- (int)channelAtPoint:(NSPoint)pt {
    if (!_host || !_host->IsLoaded()) return -1;
    CFamiTrackerDoc *doc = _host->GetDocument();
    int track = _host->GetSelectedTrack();
    int nch = doc->GetChannelCount();
    CGFloat x = kRowNumColWidth - _scrollX;
    if (pt.x < kRowNumColWidth) return -1;
    for (int c = 0; c < nch; ++c) {
        CGFloat cw = ChannelColumnWidth(doc, track, c);
        if (pt.x >= x && pt.x < x + cw) return c;
        x += cw;
    }
    return -1;
}

- (void)mouseDown:(NSEvent *)event {
    NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    int c = [self channelAtPoint:pt];
    if (c >= 0 && _host && _host->GetView()) {
        if (event.modifierFlags & NSEventModifierFlagOption) {
            _host->GetView()->SoloChannel(c, _host->GetDocument()->GetChannelCount());
        } else {
            _host->GetView()->ToggleChannelMuted(c);
        }
        [self setNeedsDisplay:YES];
    }
}

- (void)rightMouseDown:(NSEvent *)event {
    NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    int c = [self channelAtPoint:pt];
    if (c >= 0 && _host && _host->GetView() && _host->IsLoaded()) {
        _host->GetView()->SoloChannel(c, _host->GetDocument()->GetChannelCount());
        [self setNeedsDisplay:YES];
    }
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = self.bounds;
    [[NSColor windowBackgroundColor] setFill];
    NSRectFill(b);

    // Bottom separator line
    [[NSColor separatorColor] setFill];
    NSRectFill(NSMakeRect(0, b.size.height - 1, b.size.width, 1));

    if (!_host || !_host->IsLoaded()) return;
    CFamiTrackerDoc *doc = _host->GetDocument();
    CFamiTrackerView *view = _host->GetView();
    int track = _host->GetSelectedTrack();
    int nch = doc->GetChannelCount();
    int numFrames = std::max(1, static_cast<int>(doc->GetFrameCount(track)));
    int frame = std::clamp(_viewFrame, 0, numFrames - 1);
    bool playing = _host->IsPlaying();

    NSFont *hdrFont = [NSFont systemFontOfSize:11.5 weight:NSFontWeightSemibold];
    NSFont *patFont = [NSFont monospacedSystemFontOfSize:10.5 weight:NSFontWeightRegular];

    // Row corner label
    NSDictionary *cornerAttrs = @{
        NSFontAttributeName: patFont,
        NSForegroundColorAttributeName: [NSColor secondaryLabelColor]
    };
    [[NSString stringWithFormat:@"F%02X", frame] drawAtPoint:NSMakePoint(8, 12) withAttributes:cornerAttrs];

    [[NSColor separatorColor] setFill];
    NSRectFill(NSMakeRect(kRowNumColWidth - 1, 0, 1, b.size.height));

    // Clip channel headers to right of row column
    NSGraphicsContext *gc = [NSGraphicsContext currentContext];
    [gc saveGraphicsState];
    NSRectClip(NSMakeRect(kRowNumColWidth, 0, b.size.width - kRowNumColWidth, b.size.height));

    CGFloat x = kRowNumColWidth - _scrollX;
    for (int c = 0; c < nch; ++c) {
        CGFloat cw = ChannelColumnWidth(doc, track, c);
        CTrackerChannel *ch = doc->GetChannel(c);
        bool muted = view->IsChannelMuted(c);
        int patIdx = doc->GetPatternAtFrame(track, frame, c);

        // Channel title
        NSColor *nameCol = muted ? [NSColor systemRedColor] : [NSColor labelColor];
        NSDictionary *nameAttrs = @{ NSFontAttributeName: hdrFont, NSForegroundColorAttributeName: nameCol };
        NSString *chTitle = [NSString stringWithFormat:@"%s [%02X]",
                             ch ? ch->GetChannelName() : "Ch", patIdx];
        [chTitle drawInRect:NSMakeRect(x + 6, 4, cw - 12, 16) withAttributes:nameAttrs];

        // Mute badge or Live VU Meter
        NSRect meterBg = NSMakeRect(x + 6, 24, cw - 12, 7);
        NSBezierPath *bgPath = [NSBezierPath bezierPathWithRoundedRect:meterBg xRadius:2.5 yRadius:2.5];
        [[NSColor colorWithWhite:0.0 alpha:0.25] setFill];
        [bgPath fill];

        if (!muted) {
            float vol = (playing && ch) ? std::clamp(ch->GetVolumeMeter() / 15.0f, 0.0f, 1.0f) : 0.0f;
            if (vol > 0.01f) {
                NSRect fillR = NSMakeRect(meterBg.origin.x, meterBg.origin.y, meterBg.size.width * vol, meterBg.size.height);
                NSColor *barCol = (vol > 0.8f) ? [NSColor systemYellowColor] : [NSColor systemGreenColor];
                [barCol setFill];
                [[NSBezierPath bezierPathWithRoundedRect:fillR xRadius:2.5 yRadius:2.5] fill];
            }
        } else {
            NSDictionary *mAttrs = @{
                NSFontAttributeName: [NSFont systemFontOfSize:8.5 weight:NSFontWeightBold],
                NSForegroundColorAttributeName: [NSColor systemRedColor]
            };
            [@"MUTED" drawAtPoint:NSMakePoint(x + 8, 22) withAttributes:mAttrs];
        }

        // Right divider
        [[NSColor separatorColor] setFill];
        NSRectFill(NSMakeRect(x + cw - 1, 0, 1, b.size.height));
        x += cw;
    }

    [gc restoreGraphicsState];
}

@end

// ============================================================================
// Native CoreGraphics Retina Pattern Grid View
// ============================================================================
@protocol FTPatternViewDelegate <NSObject>
- (void)patternViewDidSelectRow:(int)row;
- (void)patternViewDidDoubleClickRow:(int)row;
@end

@interface FTPatternGridView : NSView {
    FamiTrackerHost *_host;
    int _viewFrame;
    int _selectedRow;
    int _colorSchemeIdx;
    BOOL _hexRows;
    NSFont *_monoFont;
}
@property (nonatomic, weak) id<FTPatternViewDelegate> delegate;
@property (nonatomic, assign) int viewFrame;
@property (nonatomic, assign) int selectedRow;
@property (nonatomic, assign) int colorSchemeIdx;
@property (nonatomic, assign) BOOL hexRows;

- (instancetype)initWithFrame:(NSRect)frame host:(FamiTrackerHost *)host;
- (void)updateContentSize;
- (void)scrollToRowCentered:(int)row;
@end

@implementation FTPatternGridView
@synthesize delegate = _delegate;
@synthesize viewFrame = _viewFrame;
@synthesize selectedRow = _selectedRow;
@synthesize colorSchemeIdx = _colorSchemeIdx;
@synthesize hexRows = _hexRows;

- (instancetype)initWithFrame:(NSRect)frame host:(FamiTrackerHost *)host {
    self = [super initWithFrame:frame];
    if (self) {
        _host = host;
        _colorSchemeIdx = 2; // Renoise dark default
        _hexRows = YES;
        _monoFont = [NSFont fontWithName:@"Menlo" size:12.5];
        if (!_monoFont) {
            _monoFont = [NSFont monospacedSystemFontOfSize:12.5 weight:NSFontWeightRegular];
        }
    }
    return self;
}

- (BOOL)isFlipped { return YES; }

- (void)updateContentSize {
    if (!_host || !_host->IsLoaded()) {
        [self setFrameSize:NSMakeSize(600, 400)];
        return;
    }
    CFamiTrackerDoc *doc = _host->GetDocument();
    int track = _host->GetSelectedTrack();
    int nch = doc->GetChannelCount();
    int rows = static_cast<int>(doc->GetPatternLength(track));

    CGFloat totalW = kRowNumColWidth;
    for (int c = 0; c < nch; ++c) {
        totalW += ChannelColumnWidth(doc, track, c);
    }
    CGFloat totalH = std::max<CGFloat>(rows * kPatternRowHeight + 8.0, 200.0);
    [self setFrameSize:NSMakeSize(std::max<CGFloat>(totalW, self.superview ? self.superview.bounds.size.width : 600), totalH)];
    [self setNeedsDisplay:YES];
}

- (void)scrollToRowCentered:(int)row {
    NSScrollView *sv = self.enclosingScrollView;
    if (!sv) return;
    NSRect vis = sv.documentVisibleRect;
    CGFloat targetY = row * kPatternRowHeight - vis.size.height * 0.42;
    CGFloat maxY = std::max<CGFloat>(0.0, self.bounds.size.height - vis.size.height);
    targetY = std::clamp<CGFloat>(targetY, 0.0, maxY);
    [self scrollPoint:NSMakePoint(vis.origin.x, targetY)];
}

- (void)mouseDown:(NSEvent *)event {
    if (!_host || !_host->IsLoaded()) return;
    NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    int row = static_cast<int>(pt.y / kPatternRowHeight);
    CFamiTrackerDoc *doc = _host->GetDocument();
    int rows = static_cast<int>(doc->GetPatternLength(_host->GetSelectedTrack()));
    if (row >= 0 && row < rows) {
        _selectedRow = row;
        [self setNeedsDisplay:YES];
        if (event.clickCount >= 2) {
            [_delegate patternViewDidDoubleClickRow:row];
        } else {
            [_delegate patternViewDidSelectRow:row];
        }
    }
}

- (void)drawRect:(NSRect)dirtyRect {
    const COLOR_SCHEME &scheme = SchemeForIndex(_colorSchemeIdx);
    NSColor *bgColor = ColorFromCOLORREF(scheme.BACKGROUND);
    [bgColor setFill];
    NSRectFill(dirtyRect);

    if (!_host || !_host->IsLoaded()) return;
    CFamiTrackerDoc *doc = _host->GetDocument();
    CSoundGen *sg = _host->GetSoundGen();
    CFamiTrackerView *view = _host->GetView();

    const int track = _host->GetSelectedTrack();
    const int nch = doc->GetChannelCount();
    const int numFrames = std::max(1, static_cast<int>(doc->GetFrameCount(track)));
    const int frame = std::clamp(_viewFrame, 0, numFrames - 1);
    const int patternLen = static_cast<int>(doc->GetPatternLength(track));
    const int hi1 = std::max(1, doc->GetFirstHighlight());
    const int hi2 = std::max(1, doc->GetSecondHighlight());
    const bool playing = _host->IsPlaying();
    const int playFrame = playing ? sg->GetPlayerFrame() : -1;
    const int playRow = playing ? sg->GetPlayerRow() : -1;

    int firstRow = std::max(0, static_cast<int>(std::floor(dirtyRect.origin.y / kPatternRowHeight)));
    int lastRow = std::min(patternLen - 1, static_cast<int>(std::ceil(NSMaxY(dirtyRect) / kPatternRowHeight)));

    NSColor *bgHi1 = ColorFromCOLORREF(scheme.BACKGROUND_HILITE);
    NSColor *bgHi2 = ColorFromCOLORREF(scheme.BACKGROUND_HILITE2);
    NSColor *bgPlay = [NSColor colorWithSRGBRed:0.20 green:0.36 blue:0.62 alpha:0.85];
    NSColor *bgSel = [NSColor colorWithSRGBRed:0.24 green:0.28 blue:0.38 alpha:0.70];

    NSColor *colNorm = ColorFromCOLORREF(scheme.TEXT_NORMAL);
    NSColor *colHi1 = ColorFromCOLORREF(scheme.TEXT_HILITE);
    NSColor *colHi2 = ColorFromCOLORREF(scheme.TEXT_HILITE2);
    NSColor *colInst = ColorFromCOLORREF(scheme.TEXT_INSTRUMENT);
    NSColor *colVol = ColorFromCOLORREF(scheme.TEXT_VOLUME);
    NSColor *colEff = ColorFromCOLORREF(scheme.TEXT_EFFECT);
    NSColor *colDim = [NSColor colorWithWhite:0.50 alpha:0.55];
    NSColor *colDiv = [NSColor colorWithWhite:1.0 alpha:0.10];

    NSDictionary *attrNorm = @{ NSFontAttributeName: _monoFont, NSForegroundColorAttributeName: colNorm };
    NSDictionary *attrHi1  = @{ NSFontAttributeName: _monoFont, NSForegroundColorAttributeName: colHi1 };
    NSDictionary *attrHi2  = @{ NSFontAttributeName: _monoFont, NSForegroundColorAttributeName: colHi2 };
    NSDictionary *attrInst = @{ NSFontAttributeName: _monoFont, NSForegroundColorAttributeName: colInst };
    NSDictionary *attrVol  = @{ NSFontAttributeName: _monoFont, NSForegroundColorAttributeName: colVol };
    NSDictionary *attrEff  = @{ NSFontAttributeName: _monoFont, NSForegroundColorAttributeName: colEff };
    NSDictionary *attrDim  = @{ NSFontAttributeName: _monoFont, NSForegroundColorAttributeName: colDim };
    NSDictionary *attrMute = @{ NSFontAttributeName: _monoFont, NSForegroundColorAttributeName: [colDim colorWithAlphaComponent:0.35] };

    for (int r = firstRow; r <= lastRow; ++r) {
        CGFloat y = r * kPatternRowHeight;
        NSRect rowRect = NSMakeRect(dirtyRect.origin.x, y, dirtyRect.size.width, kPatternRowHeight);

        bool isPlayRow = playing && (frame == playFrame) && (r == playRow);
        bool isSelRow = (!playing) && (r == _selectedRow);
        bool isHi2 = (r % hi2 == 0);
        bool isHi1 = (r % hi1 == 0);

        if (isPlayRow) {
            [bgPlay setFill];
            NSRectFill(rowRect);
        } else if (isSelRow) {
            [bgSel setFill];
            NSRectFill(rowRect);
        } else if (isHi2) {
            [bgHi2 setFill];
            NSRectFill(rowRect);
        } else if (isHi1) {
            [bgHi1 setFill];
            NSRectFill(rowRect);
        }

        // Row number
        char rowStr[16];
        if (_hexRows) std::snprintf(rowStr, sizeof(rowStr), "%02X", r);
        else std::snprintf(rowStr, sizeof(rowStr), "%03d", r);
        NSDictionary *rowAttrs = isHi2 ? attrHi2 : (isHi1 ? attrHi1 : attrDim);
        [[NSString stringWithUTF8String:rowStr] drawAtPoint:NSMakePoint(10, y + 1) withAttributes:rowAttrs];

        // Channels
        CGFloat x = kRowNumColWidth;
        for (int c = 0; c < nch; ++c) {
            CGFloat cw = ChannelColumnWidth(doc, track, c);
            if (x + cw >= dirtyRect.origin.x && x <= NSMaxX(dirtyRect)) {
                stChanNote cell{};
                doc->GetNoteData(track, frame, c, r, &cell);
                bool muted = view->IsChannelMuted(c);
                bool isNoise = (doc->GetChannelType(c) == CHANID_NOISE);
                int effCols = doc->GetEffColumns(track, c) + 1;

                char noteBuf[8];
                FormatNoteCell(cell, isNoise, noteBuf);
                NSDictionary *nAttr = muted ? attrMute : ((cell.Note == NONE) ? attrDim : (isHi2 ? attrHi2 : (isHi1 ? attrHi1 : attrNorm)));
                [[NSString stringWithUTF8String:noteBuf] drawAtPoint:NSMakePoint(x + 6, y + 1) withAttributes:nAttr];

                // Instrument
                char instBuf[8];
                if (cell.Instrument < MAX_INSTRUMENTS) {
                    std::snprintf(instBuf, sizeof(instBuf), "%02X", cell.Instrument);
                } else {
                    std::strcpy(instBuf, "..");
                }
                NSDictionary *iAttr = muted ? attrMute : ((cell.Instrument < MAX_INSTRUMENTS) ? attrInst : attrDim);
                [[NSString stringWithUTF8String:instBuf] drawAtPoint:NSMakePoint(x + 34, y + 1) withAttributes:iAttr];

                // Volume
                char volBuf[4];
                if (cell.Vol < MAX_VOLUME) {
                    std::snprintf(volBuf, sizeof(volBuf), "%X", cell.Vol);
                } else {
                    std::strcpy(volBuf, ".");
                }
                NSDictionary *vAttr = muted ? attrMute : ((cell.Vol < MAX_VOLUME) ? attrVol : attrDim);
                [[NSString stringWithUTF8String:volBuf] drawAtPoint:NSMakePoint(x + 54, y + 1) withAttributes:vAttr];

                // Effects
                for (int e = 0; e < effCols; ++e) {
                    char effBuf[8];
                    if (cell.EffNumber[e] != EF_NONE) {
                        std::snprintf(effBuf, sizeof(effBuf), "%c%02X", EffectChar(cell.EffNumber[e]), cell.EffParam[e]);
                    } else {
                        std::strcpy(effBuf, "...");
                    }
                    NSDictionary *eAttr = muted ? attrMute : ((cell.EffNumber[e] != EF_NONE) ? attrEff : attrDim);
                    [[NSString stringWithUTF8String:effBuf] drawAtPoint:NSMakePoint(x + 68 + e * 34, y + 1) withAttributes:eAttr];
                }
            }
            x += cw;
        }
    }

    // Vertical column dividers
    [colDiv setFill];
    NSRectFill(NSMakeRect(kRowNumColWidth - 1, dirtyRect.origin.y, 1, dirtyRect.size.height));
    CGFloat x = kRowNumColWidth;
    for (int c = 0; c < nch; ++c) {
        x += ChannelColumnWidth(doc, track, c);
        NSRectFill(NSMakeRect(x - 1, dirtyRect.origin.y, 1, dirtyRect.size.height));
    }
}

@end

// ============================================================================
// Drag-and-Drop Container Window
// ============================================================================
@interface FTMainWindow : NSWindow
@property (nonatomic, weak) FTAppDelegate *appDelegateRef;
@end

// ============================================================================
// Main Application Delegate & Controller
// ============================================================================
@interface FTAppDelegate : NSObject <NSApplicationDelegate, NSTableViewDataSource, NSTableViewDelegate,
                                     NSToolbarDelegate, FTPatternViewDelegate, NSWindowDelegate> {
    FamiTrackerHost _host;
    std::vector<DemoSongEntry> _demoSongs;
    std::vector<int> _usedInstruments;
    std::vector<int> _usedSamples;

    FTMainWindow *_window;
    NSTimer *_uiTimer;

    // Toolbar controls
    NSButton *_playStopBtn;
    NSPopUpButton *_trackPopup;
    NSButton *_followCheckbox;
    FTVisualizerView *_visualizer;

    // Root views (Welcome vs Tracker SplitView)
    NSView *_contentHost;
    NSView *_welcomeView;
    NSSplitView *_splitView;

    // Welcome table
    NSTableView *_demoTable;

    // Left pane (Frame Order + Song Info)
    NSTableView *_frameTable;
    NSTextField *_songTitleLabel;
    NSTextField *_songAuthorLabel;
    NSTextField *_songMetaLabel;

    // Center pane (Pattern Header + Pattern ScrollView)
    FTPatternHeaderView *_patternHeader;
    NSScrollView *_patternScroll;
    FTPatternGridView *_patternGrid;

    // Right pane (Inspector tabs)
    NSTableView *_instTable;
    NSTextField *_instInfoLabel;
    FTGraphPlotView *_graph1;
    FTGraphPlotView *_graph2;
    FTGraphPlotView *_graph3;

    NSTableView *_sampleTable;
    NSTextField *_sampleSummaryLabel;
    NSButton *_previewSampleBtn;

    NSSlider *_volSlider;
    NSSlider *_bassSlider;
    NSSlider *_trebleSlider;
    NSSlider *_dampSlider;
    NSTextField *_volValLabel;
    NSTextField *_bassValLabel;
    NSTextField *_trebleValLabel;
    NSTextField *_dampValLabel;
    NSTextField *_propsLabel;
    NSTextView *_commentsTextView;

    // Status bar
    NSTextField *_statusLabel;
    NSTextField *_telemetryLabel;

    // Menu items needing state sync
    NSMenuItem *_followMenuItem;
    NSMenuItem *_hexMenuItem;
    NSMenuItem *_schemeItems[3];

    // Export Sheet controls
    NSPanel *_exportPanel;
    NSPopUpButton *_exportFormatPopup;
    NSPopUpButton *_exportWavModePopup;
    NSTextField *_exportWavParamField;
    NSPopUpButton *_exportMachinePopup;
    NSButton *_exportPalCheck;
    NSProgressIndicator *_exportProgress;
    NSButton *_exportRunBtn;
    NSButton *_exportCancelRenderBtn;
    NSTextView *_exportLogView;
    BOOL _wasRenderingWAV;
    std::string _lastExportPath;

    // State
    int _viewFrame;
    int _viewRow;
    int _lastSyncedFrame;
    int _lastSyncedRow;
    BOOL _followMode;
    BOOL _hexRows;
    int _colorSchemeIdx;
    BOOL _hasLoadedFile;
    std::string _pendingStartupFile;
}
- (void)openFTMPath:(const std::string &)path autoPlay:(BOOL)autoPlay;
@end

@implementation FTMainWindow
- (void)keyDown:(NSEvent *)event {
    NSString *chars = event.charactersIgnoringModifiers;
    if (event.keyCode == 49) { // Space
        [self.appDelegateRef performSelector:@selector(actionTogglePlay:) withObject:self];
        return;
    } else if (event.keyCode == 36) { // Return
        if (event.modifierFlags & NSEventModifierFlagShift) {
            [self.appDelegateRef performSelector:@selector(actionRepeatPattern:) withObject:self];
        } else {
            [self.appDelegateRef performSelector:@selector(actionPlayFromStart:) withObject:self];
        }
        return;
    } else if (event.keyCode == 53) { // Escape
        [self.appDelegateRef performSelector:@selector(actionStop:) withObject:self];
        return;
    }
    (void)chars;
    [super keyDown:event];
}
@end

@implementation FTAppDelegate

- (instancetype)initWithStartupFile:(const std::string &)path {
    self = [super init];
    if (self) {
        _pendingStartupFile = path;
        _followMode = YES;
        _hexRows = YES;
        _colorSchemeIdx = 2;
        _viewFrame = 0;
        _viewRow = 0;
        _lastSyncedFrame = -1;
        _lastSyncedRow = -1;
        _hasLoadedFile = NO;
        _wasRenderingWAV = NO;
    }
    return self;
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    _demoSongs = DiscoverDemoSongs();

    if (!_host.Initialize(false)) {
        NSAlert *alert = [[NSAlert alloc] init];
        alert.messageText = @"Failed to initialize FamiTracker Audio Engine";
        [alert runModal];
        [NSApp terminate:nil];
        return;
    }

    [self buildMainMenu];
    [self buildMainWindow];
    [self buildExportSheet];

    if (!_pendingStartupFile.empty() && fs::exists(_pendingStartupFile)) {
        [self openFTMPath:_pendingStartupFile autoPlay:NO];
    } else {
        [self showWelcomeMode:YES];
    }

    _uiTimer = [NSTimer scheduledTimerWithTimeInterval:(1.0 / 60.0)
                                                target:self
                                              selector:@selector(onUITick:)
                                              userInfo:nil
                                               repeats:YES];

    [_window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)application:(NSApplication *)sender openFile:(NSString *)filename {
    (void)sender;
    if (filename && filename.length > 0) {
        if (_window) {
            [self openFTMPath:[filename UTF8String] autoPlay:NO];
        } else {
            _pendingStartupFile = [filename UTF8String];
        }
        return YES;
    }
    return NO;
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    (void)sender;
    return YES;
}

- (void)applicationWillTerminate:(NSNotification *)notification {
    (void)notification;
    [_uiTimer invalidate];
    _uiTimer = nil;
    _host.Shutdown();
}

// ============================================================================
// Native macOS Menu Bar
// ============================================================================
- (void)buildMainMenu {
    NSMenu *mainMenu = [[NSMenu alloc] init];

    // App Menu
    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    NSMenu *appMenu = [[NSMenu alloc] initWithTitle:@"FamiTracker"];
    [appMenu addItemWithTitle:@"About FamiTracker" action:@selector(actionAbout:) keyEquivalent:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:@"Hide FamiTracker" action:@selector(hide:) keyEquivalent:@"h"];
    NSMenuItem *hideOthers = [appMenu addItemWithTitle:@"Hide Others" action:@selector(hideOtherApplications:) keyEquivalent:@"h"];
    hideOthers.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagOption;
    [appMenu addItemWithTitle:@"Show All" action:@selector(unhideAllApplications:) keyEquivalent:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:@"Quit FamiTracker" action:@selector(terminate:) keyEquivalent:@"q"];
    appItem.submenu = appMenu;
    [mainMenu addItem:appItem];

    // File Menu
    NSMenuItem *fileItem = [[NSMenuItem alloc] init];
    NSMenu *fileMenu = [[NSMenu alloc] initWithTitle:@"File"];
    [fileMenu addItemWithTitle:@"Open .ftm..." action:@selector(actionOpenFile:) keyEquivalent:@"o"];

    if (!_demoSongs.empty()) {
        NSMenuItem *demoParent = [[NSMenuItem alloc] initWithTitle:@"Open Demo Song" action:nil keyEquivalent:@""];
        NSMenu *demoMenu = [[NSMenu alloc] initWithTitle:@"Open Demo Song"];
        for (size_t i = 0; i < _demoSongs.size(); ++i) {
            NSMenuItem *mi = [[NSMenuItem alloc] initWithTitle:NSStringFromLegacy(_demoSongs[i].name.c_str())
                                                        action:@selector(actionOpenDemoFromMenu:)
                                                 keyEquivalent:@""];
            mi.tag = static_cast<NSInteger>(i);
            [demoMenu addItem:mi];
        }
        demoParent.submenu = demoMenu;
        [fileMenu addItem:demoParent];
    }

    [fileMenu addItem:[NSMenuItem separatorItem]];
    [fileMenu addItemWithTitle:@"Export (WAV / NSF / NES / ASM / TXT)..." action:@selector(actionShowExport:) keyEquivalent:@"e"];
    [fileMenu addItem:[NSMenuItem separatorItem]];
    [fileMenu addItemWithTitle:@"Close Module" action:@selector(actionCloseModule:) keyEquivalent:@"w"];
    fileItem.submenu = fileMenu;
    [mainMenu addItem:fileItem];

    // Tracker Menu
    NSMenuItem *trkItem = [[NSMenuItem alloc] init];
    NSMenu *trkMenu = [[NSMenu alloc] initWithTitle:@"Tracker"];
    [trkMenu addItemWithTitle:@"Play / Stop" action:@selector(actionTogglePlay:) keyEquivalent:@" "];
    [trkMenu addItemWithTitle:@"Play from Start" action:@selector(actionPlayFromStart:) keyEquivalent:@"\r"];
    NSMenuItem *repItem = [trkMenu addItemWithTitle:@"Repeat Pattern" action:@selector(actionRepeatPattern:) keyEquivalent:@"\r"];
    repItem.keyEquivalentModifierMask = NSEventModifierFlagShift;
    [trkMenu addItemWithTitle:@"Stop" action:@selector(actionStop:) keyEquivalent:@""];
    [trkMenu addItem:[NSMenuItem separatorItem]];
    [trkMenu addItemWithTitle:@"Unmute All Channels" action:@selector(actionUnmuteAll:) keyEquivalent:@""];
    trkItem.submenu = trkMenu;
    [mainMenu addItem:trkItem];

    // View Menu
    NSMenuItem *viewItem = [[NSMenuItem alloc] init];
    NSMenu *viewMenu = [[NSMenu alloc] initWithTitle:@"View"];
    _followMenuItem = [viewMenu addItemWithTitle:@"Follow Playback" action:@selector(actionToggleFollow:) keyEquivalent:@"f"];
    _followMenuItem.state = NSControlStateValueOn;
    _hexMenuItem = [viewMenu addItemWithTitle:@"Hex Row Numbers" action:@selector(actionToggleHexRows:) keyEquivalent:@""];
    _hexMenuItem.state = NSControlStateValueOn;
    [viewMenu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *schemeParent = [[NSMenuItem alloc] initWithTitle:@"Pattern Color Scheme" action:nil keyEquivalent:@""];
    NSMenu *schemeMenu = [[NSMenu alloc] initWithTitle:@"Pattern Color Scheme"];
    NSArray<NSString *> *schemeNames = @[ @"Default (Classic Green)", @"Monochrome", @"Renoise (Dark)" ];
    for (int i = 0; i < 3; ++i) {
        NSMenuItem *si = [[NSMenuItem alloc] initWithTitle:schemeNames[i] action:@selector(actionSelectScheme:) keyEquivalent:@""];
        si.tag = i;
        si.state = (i == _colorSchemeIdx) ? NSControlStateValueOn : NSControlStateValueOff;
        _schemeItems[i] = si;
        [schemeMenu addItem:si];
    }
    schemeParent.submenu = schemeMenu;
    [viewMenu addItem:schemeParent];

    viewItem.submenu = viewMenu;
    [mainMenu addItem:viewItem];

    // Window Menu
    NSMenuItem *winItem = [[NSMenuItem alloc] init];
    NSMenu *winMenu = [[NSMenu alloc] initWithTitle:@"Window"];
    [winMenu addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [winMenu addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
    winItem.submenu = winMenu;
    [mainMenu addItem:winItem];
    [NSApp setWindowsMenu:winMenu];

    [NSApp setMainMenu:mainMenu];
}

// ============================================================================
// Main Window + Native Toolbar + 3-Pane SplitView
// ============================================================================
- (void)buildMainWindow {
    NSRect frame = NSMakeRect(0, 0, 1340, 820);
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                              NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    _window = [[FTMainWindow alloc] initWithContentRect:frame styleMask:style backing:NSBackingStoreBuffered defer:NO];
    _window.appDelegateRef = self;
    _window.delegate = self;
    _window.title = @"FamiTracker";
    _window.minSize = NSMakeSize(960, 600);
    [_window center];
    [_window registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];

    // Native macOS Toolbar
    NSToolbar *toolbar = [[NSToolbar alloc] initWithIdentifier:@"FamiTrackerToolbar"];
    toolbar.delegate = self;
    toolbar.displayMode = NSToolbarDisplayModeIconOnly;
    toolbar.allowsUserCustomization = NO;
    _window.toolbar = toolbar;
    if (@available(macOS 11.0, *)) {
        _window.toolbarStyle = NSWindowToolbarStyleUnified;
    }

    NSView *root = _window.contentView;

    // Status bar at bottom
    NSVisualEffectView *statusBar = [[NSVisualEffectView alloc] initWithFrame:NSZeroRect];
    statusBar.translatesAutoresizingMaskIntoConstraints = NO;
    statusBar.material = NSVisualEffectMaterialHeaderView;
    statusBar.blendingMode = NSVisualEffectBlendingModeWithinWindow;
    [root addSubview:statusBar];

    NSBox *statusSep = [[NSBox alloc] initWithFrame:NSZeroRect];
    statusSep.translatesAutoresizingMaskIntoConstraints = NO;
    statusSep.boxType = NSBoxSeparator;
    [statusBar addSubview:statusSep];

    _statusLabel = [NSTextField labelWithString:@"Ready — open an .ftm module or select a Demo Song."];
    _statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _statusLabel.font = [NSFont systemFontOfSize:11.5];
    _statusLabel.textColor = [NSColor secondaryLabelColor];
    [statusBar addSubview:_statusLabel];

    _telemetryLabel = [NSTextField labelWithString:@""];
    _telemetryLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _telemetryLabel.font = [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightRegular];
    _telemetryLabel.textColor = [NSColor labelColor];
    _telemetryLabel.alignment = NSTextAlignmentRight;
    [statusBar addSubview:_telemetryLabel];

    // Content host above status bar
    _contentHost = [[NSView alloc] initWithFrame:NSZeroRect];
    _contentHost.translatesAutoresizingMaskIntoConstraints = NO;
    [root addSubview:_contentHost];

    [NSLayoutConstraint activateConstraints:@[
        [statusBar.leadingAnchor constraintEqualToAnchor:root.leadingAnchor],
        [statusBar.trailingAnchor constraintEqualToAnchor:root.trailingAnchor],
        [statusBar.bottomAnchor constraintEqualToAnchor:root.bottomAnchor],
        [statusBar.heightAnchor constraintEqualToConstant:26],

        [statusSep.leadingAnchor constraintEqualToAnchor:statusBar.leadingAnchor],
        [statusSep.trailingAnchor constraintEqualToAnchor:statusBar.trailingAnchor],
        [statusSep.topAnchor constraintEqualToAnchor:statusBar.topAnchor],

        [_statusLabel.leadingAnchor constraintEqualToAnchor:statusBar.leadingAnchor constant:12],
        [_statusLabel.centerYAnchor constraintEqualToAnchor:statusBar.centerYAnchor],

        [_telemetryLabel.trailingAnchor constraintEqualToAnchor:statusBar.trailingAnchor constant:-12],
        [_telemetryLabel.centerYAnchor constraintEqualToAnchor:statusBar.centerYAnchor],
        [_telemetryLabel.leadingAnchor constraintGreaterThanOrEqualToAnchor:_statusLabel.trailingAnchor constant:16],

        [_contentHost.leadingAnchor constraintEqualToAnchor:root.leadingAnchor],
        [_contentHost.trailingAnchor constraintEqualToAnchor:root.trailingAnchor],
        [_contentHost.topAnchor constraintEqualToAnchor:root.topAnchor],
        [_contentHost.bottomAnchor constraintEqualToAnchor:statusBar.topAnchor],
    ]];

    [self buildWelcomeView];
    [self buildTrackerSplitView];
}

// Drag & drop support on window
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    (void)sender;
    return NSDragOperationCopy;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    NSPasteboard *pb = [sender draggingPasteboard];
    NSURL *url = [NSURL URLFromPasteboard:pb];
    if (url && url.isFileURL) {
        [self openFTMPath:[url.path UTF8String] autoPlay:NO];
        return YES;
    }
    return NO;
}

// ============================================================================
// NSToolbarDelegate
// ============================================================================
static NSString *const kTBPlay       = @"FTPlay";
static NSString *const kTBFromCursor = @"FTFromCursor";
static NSString *const kTBLoopPat    = @"FTLoopPat";
static NSString *const kTBTrack      = @"FTTrack";
static NSString *const kTBFollow     = @"FTFollow";
static NSString *const kTBExport     = @"FTExport";
static NSString *const kTBVisualizer = @"FTVisualizer";

- (NSArray<NSToolbarItemIdentifier> *)toolbarAllowedItemIdentifiers:(NSToolbar *)toolbar {
    (void)toolbar;
    return @[ kTBPlay, kTBFromCursor, kTBLoopPat, NSToolbarSpaceItemIdentifier,
              kTBTrack, kTBFollow, NSToolbarFlexibleSpaceItemIdentifier,
              kTBVisualizer, NSToolbarSpaceItemIdentifier, kTBExport ];
}

- (NSArray<NSToolbarItemIdentifier> *)toolbarDefaultItemIdentifiers:(NSToolbar *)toolbar {
    return [self toolbarAllowedItemIdentifiers:toolbar];
}

- (NSToolbarItem *)toolbar:(NSToolbar *)toolbar itemForItemIdentifier:(NSToolbarItemIdentifier)ident willBeInsertedIntoToolbar:(BOOL)flag {
    (void)toolbar; (void)flag;
    NSToolbarItem *item = [[NSToolbarItem alloc] initWithItemIdentifier:ident];

    if ([ident isEqualToString:kTBPlay]) {
        NSButton *btn = [NSButton buttonWithTitle:@"Play" target:self action:@selector(actionTogglePlay:)];
        btn.bezelStyle = NSBezelStyleTexturedRounded;
        if (@available(macOS 11.0, *)) {
            btn.image = [NSImage imageWithSystemSymbolName:@"play.fill" accessibilityDescription:@"Play"];
            btn.imagePosition = NSImageLeading;
        }
        btn.frame = NSMakeRect(0, 0, 74, 28);
        _playStopBtn = btn;
        item.view = btn;
        item.label = @"Play / Stop";
        item.toolTip = @"Play or Stop (Space)";
    } else if ([ident isEqualToString:kTBFromCursor]) {
        NSButton *btn = [NSButton buttonWithTitle:@"Cursor" target:self action:@selector(actionPlayFromCursor:)];
        btn.bezelStyle = NSBezelStyleTexturedRounded;
        if (@available(macOS 11.0, *)) {
            btn.image = [NSImage imageWithSystemSymbolName:@"play.rectangle" accessibilityDescription:@"Play from Cursor"];
            btn.imagePosition = NSImageLeading;
        }
        btn.frame = NSMakeRect(0, 0, 80, 28);
        item.view = btn;
        item.label = @"From Cursor";
        item.toolTip = @"Play from selected row";
    } else if ([ident isEqualToString:kTBLoopPat]) {
        NSButton *btn = [NSButton buttonWithTitle:@"Loop" target:self action:@selector(actionRepeatPattern:)];
        btn.bezelStyle = NSBezelStyleTexturedRounded;
        if (@available(macOS 11.0, *)) {
            btn.image = [NSImage imageWithSystemSymbolName:@"repeat" accessibilityDescription:@"Loop Pattern"];
            btn.imagePosition = NSImageLeading;
        }
        btn.frame = NSMakeRect(0, 0, 72, 28);
        item.view = btn;
        item.label = @"Loop Pattern";
        item.toolTip = @"Repeat current pattern (Shift+Return)";
    } else if ([ident isEqualToString:kTBTrack]) {
        NSPopUpButton *pop = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 0, 190, 26) pullsDown:NO];
        [pop addItemWithTitle:@"No Module Loaded"];
        pop.target = self;
        pop.action = @selector(actionTrackChanged:);
        pop.enabled = NO;
        _trackPopup = pop;
        item.view = pop;
        item.label = @"Track";
    } else if ([ident isEqualToString:kTBFollow]) {
        NSButton *chk = [NSButton checkboxWithTitle:@"Follow" target:self action:@selector(actionToggleFollow:)];
        chk.state = NSControlStateValueOn;
        _followCheckbox = chk;
        item.view = chk;
        item.label = @"Follow";
    } else if ([ident isEqualToString:kTBVisualizer]) {
        FTVisualizerView *vis = [[FTVisualizerView alloc] initWithFrame:NSMakeRect(0, 0, 210, 30) host:&_host];
        _visualizer = vis;
        item.view = vis;
        item.label = @"Visualizer";
    } else if ([ident isEqualToString:kTBExport]) {
        NSButton *btn = [NSButton buttonWithTitle:@"Export..." target:self action:@selector(actionShowExport:)];
        btn.bezelStyle = NSBezelStyleTexturedRounded;
        if (@available(macOS 11.0, *)) {
            btn.image = [NSImage imageWithSystemSymbolName:@"square.and.arrow.up" accessibilityDescription:@"Export"];
            btn.imagePosition = NSImageLeading;
        }
        btn.frame = NSMakeRect(0, 0, 88, 28);
        item.view = btn;
        item.label = @"Export";
        item.toolTip = @"Export WAV, NSF, NES, BIN, ASM, or TXT (Cmd+E)";
    }

    return item;
}

// ============================================================================
// Welcome View (Native Demo Song Browser + Open File)
// ============================================================================
- (void)buildWelcomeView {
    _welcomeView = [[NSView alloc] initWithFrame:NSZeroRect];
    _welcomeView.translatesAutoresizingMaskIntoConstraints = NO;
    [_contentHost addSubview:_welcomeView];

    [NSLayoutConstraint activateConstraints:@[
        [_welcomeView.leadingAnchor constraintEqualToAnchor:_contentHost.leadingAnchor],
        [_welcomeView.trailingAnchor constraintEqualToAnchor:_contentHost.trailingAnchor],
        [_welcomeView.topAnchor constraintEqualToAnchor:_contentHost.topAnchor],
        [_welcomeView.bottomAnchor constraintEqualToAnchor:_contentHost.bottomAnchor],
    ]];

    NSTextField *heading = [NSTextField labelWithString:@"FamiTracker v0.4.6"];
    heading.translatesAutoresizingMaskIntoConstraints = NO;
    heading.font = [NSFont systemFontOfSize:26 weight:NSFontWeightBold];
    [_welcomeView addSubview:heading];

    NSTextField *sub = [NSTextField labelWithString:@"Native macOS NES / Famicom Music Player & Exporter — 2A03, VRC6, VRC7, FDS, MMC5, N163, S5B"];
    sub.translatesAutoresizingMaskIntoConstraints = NO;
    sub.font = [NSFont systemFontOfSize:13];
    sub.textColor = [NSColor secondaryLabelColor];
    [_welcomeView addSubview:sub];

    NSButton *openBtn = [NSButton buttonWithTitle:@"Open .ftm File..." target:self action:@selector(actionOpenFile:)];
    openBtn.translatesAutoresizingMaskIntoConstraints = NO;
    openBtn.bezelStyle = NSBezelStyleRounded;
    openBtn.controlSize = NSControlSizeLarge;
    openBtn.keyEquivalent = @"o";
    [_welcomeView addSubview:openBtn];

    NSTextField *demoTitle = [NSTextField labelWithString:[NSString stringWithFormat:@"Bundled Demo Songs (%zu) — Double-click to load & play:", _demoSongs.size()]];
    demoTitle.translatesAutoresizingMaskIntoConstraints = NO;
    demoTitle.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    [_welcomeView addSubview:demoTitle];

    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;

    _demoTable = [[NSTableView alloc] initWithFrame:NSZeroRect];
    _demoTable.dataSource = self;
    _demoTable.delegate = self;
    _demoTable.usesAlternatingRowBackgroundColors = YES;
    _demoTable.rowHeight = 24;
    _demoTable.target = self;
    _demoTable.doubleAction = @selector(actionDemoTableDoubleClick:);

    NSTableColumn *colChip = [[NSTableColumn alloc] initWithIdentifier:@"chip"];
    colChip.title = @"Chip";
    colChip.width = 76;
    [_demoTable addTableColumn:colChip];

    NSTableColumn *colName = [[NSTableColumn alloc] initWithIdentifier:@"name"];
    colName.title = @"Demo Module";
    colName.width = 560;
    [_demoTable addTableColumn:colName];

    scroll.documentView = _demoTable;
    [_welcomeView addSubview:scroll];

    NSButton *loadSelBtn = [NSButton buttonWithTitle:@"Load Selected" target:self action:@selector(actionDemoLoadSelected:)];
    loadSelBtn.translatesAutoresizingMaskIntoConstraints = NO;
    loadSelBtn.bezelStyle = NSBezelStyleRounded;
    [_welcomeView addSubview:loadSelBtn];

    NSButton *playSelBtn = [NSButton buttonWithTitle:@"Load & Play Selected" target:self action:@selector(actionDemoTableDoubleClick:)];
    playSelBtn.translatesAutoresizingMaskIntoConstraints = NO;
    playSelBtn.bezelStyle = NSBezelStyleRounded;
    [_welcomeView addSubview:playSelBtn];

    [NSLayoutConstraint activateConstraints:@[
        [heading.topAnchor constraintEqualToAnchor:_welcomeView.topAnchor constant:28],
        [heading.leadingAnchor constraintEqualToAnchor:_welcomeView.leadingAnchor constant:32],

        [sub.topAnchor constraintEqualToAnchor:heading.bottomAnchor constant:4],
        [sub.leadingAnchor constraintEqualToAnchor:heading.leadingAnchor],

        [openBtn.topAnchor constraintEqualToAnchor:sub.bottomAnchor constant:16],
        [openBtn.leadingAnchor constraintEqualToAnchor:heading.leadingAnchor],

        [demoTitle.topAnchor constraintEqualToAnchor:openBtn.bottomAnchor constant:24],
        [demoTitle.leadingAnchor constraintEqualToAnchor:heading.leadingAnchor],

        [scroll.topAnchor constraintEqualToAnchor:demoTitle.bottomAnchor constant:8],
        [scroll.leadingAnchor constraintEqualToAnchor:heading.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:_welcomeView.trailingAnchor constant:-32],
        [scroll.bottomAnchor constraintEqualToAnchor:loadSelBtn.topAnchor constant:-12],

        [loadSelBtn.leadingAnchor constraintEqualToAnchor:heading.leadingAnchor],
        [loadSelBtn.bottomAnchor constraintEqualToAnchor:_welcomeView.bottomAnchor constant:-20],

        [playSelBtn.leadingAnchor constraintEqualToAnchor:loadSelBtn.trailingAnchor constant:10],
        [playSelBtn.centerYAnchor constraintEqualToAnchor:loadSelBtn.centerYAnchor],
    ]];
}

// ============================================================================
// 3-Pane Tracker SplitView
// ============================================================================
- (void)buildTrackerSplitView {
    _splitView = [[NSSplitView alloc] initWithFrame:NSZeroRect];
    _splitView.translatesAutoresizingMaskIntoConstraints = NO;
    _splitView.vertical = YES;
    _splitView.dividerStyle = NSSplitViewDividerStyleThin;
    [_contentHost addSubview:_splitView];

    [NSLayoutConstraint activateConstraints:@[
        [_splitView.leadingAnchor constraintEqualToAnchor:_contentHost.leadingAnchor],
        [_splitView.trailingAnchor constraintEqualToAnchor:_contentHost.trailingAnchor],
        [_splitView.topAnchor constraintEqualToAnchor:_contentHost.topAnchor],
        [_splitView.bottomAnchor constraintEqualToAnchor:_contentHost.bottomAnchor],
    ]];

    // ---- LEFT PANE: Frame Order + Song Info ----
    NSVisualEffectView *leftPane = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0, 0, 230, 600)];
    leftPane.material = NSVisualEffectMaterialSidebar;
    leftPane.blendingMode = NSVisualEffectBlendingModeWithinWindow;

    NSTextField *frameHdr = [NSTextField labelWithString:@"FRAME ORDER"];
    frameHdr.translatesAutoresizingMaskIntoConstraints = NO;
    frameHdr.font = [NSFont systemFontOfSize:11 weight:NSFontWeightBold];
    frameHdr.textColor = [NSColor secondaryLabelColor];
    [leftPane addSubview:frameHdr];

    NSScrollView *frameScroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    frameScroll.translatesAutoresizingMaskIntoConstraints = NO;
    frameScroll.hasVerticalScroller = YES;
    frameScroll.hasHorizontalScroller = YES;
    frameScroll.drawsBackground = NO;

    _frameTable = [[NSTableView alloc] initWithFrame:NSZeroRect];
    _frameTable.dataSource = self;
    _frameTable.delegate = self;
    _frameTable.headerView = nil;
    _frameTable.rowHeight = 20;
    _frameTable.backgroundColor = [NSColor clearColor];
    _frameTable.target = self;
    _frameTable.doubleAction = @selector(actionFrameTableDoubleClick:);

    NSTableColumn *fCol = [[NSTableColumn alloc] initWithIdentifier:@"frame"];
    fCol.width = 280;
    [_frameTable addTableColumn:fCol];
    frameScroll.documentView = _frameTable;
    [leftPane addSubview:frameScroll];

    NSBox *infoSep = [[NSBox alloc] initWithFrame:NSZeroRect];
    infoSep.translatesAutoresizingMaskIntoConstraints = NO;
    infoSep.boxType = NSBoxSeparator;
    [leftPane addSubview:infoSep];

    _songTitleLabel = [NSTextField labelWithString:@""];
    _songTitleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _songTitleLabel.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    _songTitleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [leftPane addSubview:_songTitleLabel];

    _songAuthorLabel = [NSTextField labelWithString:@""];
    _songAuthorLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _songAuthorLabel.font = [NSFont systemFontOfSize:11.5];
    _songAuthorLabel.textColor = [NSColor secondaryLabelColor];
    _songAuthorLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [leftPane addSubview:_songAuthorLabel];

    _songMetaLabel = [NSTextField labelWithString:@""];
    _songMetaLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _songMetaLabel.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    _songMetaLabel.textColor = [NSColor tertiaryLabelColor];
    [leftPane addSubview:_songMetaLabel];

    [NSLayoutConstraint activateConstraints:@[
        [frameHdr.topAnchor constraintEqualToAnchor:leftPane.topAnchor constant:10],
        [frameHdr.leadingAnchor constraintEqualToAnchor:leftPane.leadingAnchor constant:10],

        [frameScroll.topAnchor constraintEqualToAnchor:frameHdr.bottomAnchor constant:6],
        [frameScroll.leadingAnchor constraintEqualToAnchor:leftPane.leadingAnchor constant:4],
        [frameScroll.trailingAnchor constraintEqualToAnchor:leftPane.trailingAnchor constant:-4],
        [frameScroll.bottomAnchor constraintEqualToAnchor:infoSep.topAnchor constant:-6],

        [infoSep.leadingAnchor constraintEqualToAnchor:leftPane.leadingAnchor constant:8],
        [infoSep.trailingAnchor constraintEqualToAnchor:leftPane.trailingAnchor constant:-8],
        [infoSep.bottomAnchor constraintEqualToAnchor:_songTitleLabel.topAnchor constant:-8],

        [_songTitleLabel.leadingAnchor constraintEqualToAnchor:leftPane.leadingAnchor constant:10],
        [_songTitleLabel.trailingAnchor constraintEqualToAnchor:leftPane.trailingAnchor constant:-10],
        [_songTitleLabel.bottomAnchor constraintEqualToAnchor:_songAuthorLabel.topAnchor constant:-2],

        [_songAuthorLabel.leadingAnchor constraintEqualToAnchor:_songTitleLabel.leadingAnchor],
        [_songAuthorLabel.trailingAnchor constraintEqualToAnchor:_songTitleLabel.trailingAnchor],
        [_songAuthorLabel.bottomAnchor constraintEqualToAnchor:_songMetaLabel.topAnchor constant:-2],

        [_songMetaLabel.leadingAnchor constraintEqualToAnchor:_songTitleLabel.leadingAnchor],
        [_songMetaLabel.trailingAnchor constraintEqualToAnchor:_songTitleLabel.trailingAnchor],
        [_songMetaLabel.bottomAnchor constraintEqualToAnchor:leftPane.bottomAnchor constant:-10],
    ]];

    // ---- CENTER PANE: Sticky Channel Header + Scrollable Pattern Grid ----
    NSView *centerPane = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 780, 600)];

    _patternHeader = [[FTPatternHeaderView alloc] initWithFrame:NSZeroRect host:&_host];
    _patternHeader.translatesAutoresizingMaskIntoConstraints = NO;
    [centerPane addSubview:_patternHeader];

    _patternScroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    _patternScroll.translatesAutoresizingMaskIntoConstraints = NO;
    _patternScroll.hasVerticalScroller = YES;
    _patternScroll.hasHorizontalScroller = YES;
    _patternScroll.borderType = NSNoBorder;

    _patternGrid = [[FTPatternGridView alloc] initWithFrame:NSMakeRect(0, 0, 780, 600) host:&_host];
    _patternGrid.delegate = self;
    _patternScroll.documentView = _patternGrid;
    [centerPane addSubview:_patternScroll];

    // Sync horizontal scroll of header with pattern scrollview
    [_patternScroll.contentView setPostsBoundsChangedNotifications:YES];
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(onPatternScrollBoundsChanged:)
                                                 name:NSViewBoundsDidChangeNotification
                                               object:_patternScroll.contentView];

    [NSLayoutConstraint activateConstraints:@[
        [_patternHeader.topAnchor constraintEqualToAnchor:centerPane.topAnchor],
        [_patternHeader.leadingAnchor constraintEqualToAnchor:centerPane.leadingAnchor],
        [_patternHeader.trailingAnchor constraintEqualToAnchor:centerPane.trailingAnchor],
        [_patternHeader.heightAnchor constraintEqualToConstant:36],

        [_patternScroll.topAnchor constraintEqualToAnchor:_patternHeader.bottomAnchor],
        [_patternScroll.leadingAnchor constraintEqualToAnchor:centerPane.leadingAnchor],
        [_patternScroll.trailingAnchor constraintEqualToAnchor:centerPane.trailingAnchor],
        [_patternScroll.bottomAnchor constraintEqualToAnchor:centerPane.bottomAnchor],
    ]];

    // ---- RIGHT PANE: Tabbed Inspector (Instruments / Samples / Audio & Info) ----
    NSView *rightPane = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 310, 600)];
    NSTabView *tabs = [[NSTabView alloc] initWithFrame:NSZeroRect];
    tabs.translatesAutoresizingMaskIntoConstraints = NO;
    tabs.tabViewType = NSTopTabsBezelBorder;
    tabs.controlSize = NSControlSizeSmall;
    [rightPane addSubview:tabs];

    [NSLayoutConstraint activateConstraints:@[
        [tabs.topAnchor constraintEqualToAnchor:rightPane.topAnchor constant:6],
        [tabs.leadingAnchor constraintEqualToAnchor:rightPane.leadingAnchor constant:6],
        [tabs.trailingAnchor constraintEqualToAnchor:rightPane.trailingAnchor constant:-6],
        [tabs.bottomAnchor constraintEqualToAnchor:rightPane.bottomAnchor constant:-6],
    ]];

    // Tab 1: Instruments
    NSTabViewItem *instTab = [[NSTabViewItem alloc] initWithIdentifier:@"inst"];
    instTab.label = @"Instruments";
    NSView *instView = [[NSView alloc] initWithFrame:NSZeroRect];

    NSScrollView *instScroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    instScroll.translatesAutoresizingMaskIntoConstraints = NO;
    instScroll.hasVerticalScroller = YES;
    instScroll.borderType = NSBezelBorder;

    _instTable = [[NSTableView alloc] initWithFrame:NSZeroRect];
    _instTable.dataSource = self;
    _instTable.delegate = self;
    _instTable.headerView = nil;
    _instTable.rowHeight = 20;
    _instTable.usesAlternatingRowBackgroundColors = YES;
    NSTableColumn *iCol = [[NSTableColumn alloc] initWithIdentifier:@"inst"];
    iCol.width = 260;
    [_instTable addTableColumn:iCol];
    instScroll.documentView = _instTable;
    [instView addSubview:instScroll];

    _instInfoLabel = [NSTextField wrappingLabelWithString:@"Select an instrument"];
    _instInfoLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _instInfoLabel.font = [NSFont systemFontOfSize:11.5];
    [instView addSubview:_instInfoLabel];

    _graph1 = [[FTGraphPlotView alloc] initWithFrame:NSZeroRect];
    _graph2 = [[FTGraphPlotView alloc] initWithFrame:NSZeroRect];
    _graph3 = [[FTGraphPlotView alloc] initWithFrame:NSZeroRect];
    _graph1.translatesAutoresizingMaskIntoConstraints = NO;
    _graph2.translatesAutoresizingMaskIntoConstraints = NO;
    _graph3.translatesAutoresizingMaskIntoConstraints = NO;
    [instView addSubview:_graph1];
    [instView addSubview:_graph2];
    [instView addSubview:_graph3];

    [NSLayoutConstraint activateConstraints:@[
        [instScroll.topAnchor constraintEqualToAnchor:instView.topAnchor constant:6],
        [instScroll.leadingAnchor constraintEqualToAnchor:instView.leadingAnchor constant:6],
        [instScroll.trailingAnchor constraintEqualToAnchor:instView.trailingAnchor constant:-6],
        [instScroll.heightAnchor constraintEqualToConstant:230],

        [_instInfoLabel.topAnchor constraintEqualToAnchor:instScroll.bottomAnchor constant:8],
        [_instInfoLabel.leadingAnchor constraintEqualToAnchor:instScroll.leadingAnchor],
        [_instInfoLabel.trailingAnchor constraintEqualToAnchor:instScroll.trailingAnchor],

        [_graph1.topAnchor constraintEqualToAnchor:_instInfoLabel.bottomAnchor constant:8],
        [_graph1.leadingAnchor constraintEqualToAnchor:instScroll.leadingAnchor],
        [_graph1.trailingAnchor constraintEqualToAnchor:instScroll.trailingAnchor],
        [_graph1.heightAnchor constraintEqualToConstant:72],

        [_graph2.topAnchor constraintEqualToAnchor:_graph1.bottomAnchor constant:6],
        [_graph2.leadingAnchor constraintEqualToAnchor:instScroll.leadingAnchor],
        [_graph2.trailingAnchor constraintEqualToAnchor:instScroll.trailingAnchor],
        [_graph2.heightAnchor constraintEqualToConstant:72],

        [_graph3.topAnchor constraintEqualToAnchor:_graph2.bottomAnchor constant:6],
        [_graph3.leadingAnchor constraintEqualToAnchor:instScroll.leadingAnchor],
        [_graph3.trailingAnchor constraintEqualToAnchor:instScroll.trailingAnchor],
        [_graph3.heightAnchor constraintEqualToConstant:72],
    ]];
    instTab.view = instView;
    [tabs addTabViewItem:instTab];

    // Tab 2: DPCM Samples
    NSTabViewItem *smpTab = [[NSTabViewItem alloc] initWithIdentifier:@"smp"];
    smpTab.label = @"Samples";
    NSView *smpView = [[NSView alloc] initWithFrame:NSZeroRect];

    _sampleSummaryLabel = [NSTextField labelWithString:@"0 samples (0.0 kB)"];
    _sampleSummaryLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _sampleSummaryLabel.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
    [smpView addSubview:_sampleSummaryLabel];

    NSScrollView *smpScroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    smpScroll.translatesAutoresizingMaskIntoConstraints = NO;
    smpScroll.hasVerticalScroller = YES;
    smpScroll.borderType = NSBezelBorder;

    _sampleTable = [[NSTableView alloc] initWithFrame:NSZeroRect];
    _sampleTable.dataSource = self;
    _sampleTable.delegate = self;
    _sampleTable.headerView = nil;
    _sampleTable.rowHeight = 20;
    _sampleTable.usesAlternatingRowBackgroundColors = YES;
    NSTableColumn *sCol = [[NSTableColumn alloc] initWithIdentifier:@"sample"];
    sCol.width = 260;
    [_sampleTable addTableColumn:sCol];
    smpScroll.documentView = _sampleTable;
    [smpView addSubview:smpScroll];

    _previewSampleBtn = [NSButton buttonWithTitle:@"Preview DPCM Sample" target:self action:@selector(actionPreviewSample:)];
    _previewSampleBtn.translatesAutoresizingMaskIntoConstraints = NO;
    _previewSampleBtn.bezelStyle = NSBezelStyleRounded;
    [smpView addSubview:_previewSampleBtn];

    [NSLayoutConstraint activateConstraints:@[
        [_sampleSummaryLabel.topAnchor constraintEqualToAnchor:smpView.topAnchor constant:8],
        [_sampleSummaryLabel.leadingAnchor constraintEqualToAnchor:smpView.leadingAnchor constant:6],

        [smpScroll.topAnchor constraintEqualToAnchor:_sampleSummaryLabel.bottomAnchor constant:6],
        [smpScroll.leadingAnchor constraintEqualToAnchor:smpView.leadingAnchor constant:6],
        [smpScroll.trailingAnchor constraintEqualToAnchor:smpView.trailingAnchor constant:-6],
        [smpScroll.bottomAnchor constraintEqualToAnchor:_previewSampleBtn.topAnchor constant:-10],

        [_previewSampleBtn.leadingAnchor constraintEqualToAnchor:smpScroll.leadingAnchor],
        [_previewSampleBtn.trailingAnchor constraintEqualToAnchor:smpScroll.trailingAnchor],
        [_previewSampleBtn.bottomAnchor constraintEqualToAnchor:smpView.bottomAnchor constant:-10],
    ]];
    smpTab.view = smpView;
    [tabs addTabViewItem:smpTab];

    // Tab 3: Audio & Info
    NSTabViewItem *audioTab = [[NSTabViewItem alloc] initWithIdentifier:@"audio"];
    audioTab.label = @"Audio / Info";
    NSView *audioView = [[NSView alloc] initWithFrame:NSZeroRect];

    _propsLabel = [NSTextField wrappingLabelWithString:@""];
    _propsLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _propsLabel.font = [NSFont systemFontOfSize:11.5];
    [audioView addSubview:_propsLabel];

    NSTextField *commHdr = [NSTextField labelWithString:@"Song Comments:"];
    commHdr.translatesAutoresizingMaskIntoConstraints = NO;
    commHdr.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightSemibold];
    [audioView addSubview:commHdr];

    NSScrollView *commScroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    commScroll.translatesAutoresizingMaskIntoConstraints = NO;
    commScroll.hasVerticalScroller = YES;
    commScroll.borderType = NSBezelBorder;
    _commentsTextView = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 260, 120)];
    _commentsTextView.editable = NO;
    _commentsTextView.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    commScroll.documentView = _commentsTextView;
    [audioView addSubview:commScroll];

    NSTextField *mixHdr = [NSTextField labelWithString:@"Mixer & Filter Settings:"];
    mixHdr.translatesAutoresizingMaskIntoConstraints = NO;
    mixHdr.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightSemibold];
    [audioView addSubview:mixHdr];

    auto makeSliderRow = [&](NSString *title, double minV, double maxV, double val, NSSlider * __strong *outSlider, NSTextField * __strong *outVal) -> NSStackView * {
        NSTextField *lbl = [NSTextField labelWithString:title];
        lbl.font = [NSFont systemFontOfSize:11];
        NSTextField *vl = [NSTextField labelWithString:[NSString stringWithFormat:@"%d", (int)val]];
        vl.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
        vl.alignment = NSTextAlignmentRight;
        NSSlider *sl = [NSSlider sliderWithValue:val minValue:minV maxValue:maxV target:self action:@selector(actionAudioSliderChanged:)];
        sl.controlSize = NSControlSizeSmall;
        *outSlider = sl;
        *outVal = vl;
        NSStackView *top = [NSStackView stackViewWithViews:@[ lbl, vl ]];
        top.orientation = NSUserInterfaceLayoutOrientationHorizontal;
        top.distribution = NSStackViewDistributionFill;
        NSStackView *row = [NSStackView stackViewWithViews:@[ top, sl ]];
        row.orientation = NSUserInterfaceLayoutOrientationVertical;
        row.alignment = NSLayoutAttributeLeading;
        row.spacing = 2;
        [sl.widthAnchor constraintEqualToAnchor:row.widthAnchor].active = YES;
        [top.widthAnchor constraintEqualToAnchor:row.widthAnchor].active = YES;
        return row;
    };

    NSStackView *rVol = makeSliderRow(@"Mix Volume (%)", 0, 100, 100, &_volSlider, &_volValLabel);
    NSStackView *rBass = makeSliderRow(@"Bass High-Pass (Hz)", 16, 4000, 30, &_bassSlider, &_bassValLabel);
    NSStackView *rTreb = makeSliderRow(@"Treble Low-Pass (Hz)", 1000, 20000, 12000, &_trebleSlider, &_trebleValLabel);
    NSStackView *rDamp = makeSliderRow(@"Treble Damping (dB)", 0, 50, 24, &_dampSlider, &_dampValLabel);

    NSButton *applyAudioBtn = [NSButton buttonWithTitle:@"Apply Audio Settings" target:self action:@selector(actionApplyAudioSettings:)];
    applyAudioBtn.bezelStyle = NSBezelStyleRounded;

    NSStackView *slidersStack = [NSStackView stackViewWithViews:@[ rVol, rBass, rTreb, rDamp, applyAudioBtn ]];
    slidersStack.translatesAutoresizingMaskIntoConstraints = NO;
    slidersStack.orientation = NSUserInterfaceLayoutOrientationVertical;
    slidersStack.alignment = NSLayoutAttributeLeading;
    slidersStack.spacing = 8;
    [audioView addSubview:slidersStack];

    [NSLayoutConstraint activateConstraints:@[
        [_propsLabel.topAnchor constraintEqualToAnchor:audioView.topAnchor constant:8],
        [_propsLabel.leadingAnchor constraintEqualToAnchor:audioView.leadingAnchor constant:6],
        [_propsLabel.trailingAnchor constraintEqualToAnchor:audioView.trailingAnchor constant:-6],

        [commHdr.topAnchor constraintEqualToAnchor:_propsLabel.bottomAnchor constant:10],
        [commHdr.leadingAnchor constraintEqualToAnchor:_propsLabel.leadingAnchor],

        [commScroll.topAnchor constraintEqualToAnchor:commHdr.bottomAnchor constant:4],
        [commScroll.leadingAnchor constraintEqualToAnchor:_propsLabel.leadingAnchor],
        [commScroll.trailingAnchor constraintEqualToAnchor:_propsLabel.trailingAnchor],
        [commScroll.heightAnchor constraintEqualToConstant:110],

        [mixHdr.topAnchor constraintEqualToAnchor:commScroll.bottomAnchor constant:12],
        [mixHdr.leadingAnchor constraintEqualToAnchor:_propsLabel.leadingAnchor],

        [slidersStack.topAnchor constraintEqualToAnchor:mixHdr.bottomAnchor constant:6],
        [slidersStack.leadingAnchor constraintEqualToAnchor:_propsLabel.leadingAnchor],
        [slidersStack.trailingAnchor constraintEqualToAnchor:_propsLabel.trailingAnchor],
        [rVol.widthAnchor constraintEqualToAnchor:slidersStack.widthAnchor],
        [rBass.widthAnchor constraintEqualToAnchor:slidersStack.widthAnchor],
        [rTreb.widthAnchor constraintEqualToAnchor:slidersStack.widthAnchor],
        [rDamp.widthAnchor constraintEqualToAnchor:slidersStack.widthAnchor],
        [applyAudioBtn.widthAnchor constraintEqualToAnchor:slidersStack.widthAnchor],
    ]];
    audioTab.view = audioView;
    [tabs addTabViewItem:audioTab];

    [_splitView addArrangedSubview:leftPane];
    [_splitView addArrangedSubview:centerPane];
    [_splitView addArrangedSubview:rightPane];
    [_splitView setHoldingPriority:NSLayoutPriorityDefaultHigh forSubviewAtIndex:0];
    [_splitView setHoldingPriority:NSLayoutPriorityDefaultLow forSubviewAtIndex:1];
    [_splitView setHoldingPriority:NSLayoutPriorityDefaultHigh forSubviewAtIndex:2];
}

// ============================================================================
// Native Export Sheet
// ============================================================================
- (void)buildExportSheet {
    _exportPanel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 520, 420)
                                              styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable)
                                                backing:NSBackingStoreBuffered
                                                  defer:YES];
    _exportPanel.title = @"Export FamiTracker Module";
    NSView *cv = _exportPanel.contentView;

    NSTextField *fmtLbl = [NSTextField labelWithString:@"Format:"];
    fmtLbl.translatesAutoresizingMaskIntoConstraints = NO;
    [cv addSubview:fmtLbl];

    _exportFormatPopup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    _exportFormatPopup.translatesAutoresizingMaskIntoConstraints = NO;
    [_exportFormatPopup addItemsWithTitles:@[
        @"WAV Audio (*.wav)",
        @"Nintendo Sound Format (*.nsf)",
        @"NES ROM Image (*.nes)",
        @"NES PRG Image (*.prg)",
        @"Raw Binary + DPCM (*.bin)",
        @"6502 Assembly (*.asm)",
        @"FamiTracker Text (*.txt)"
    ]];
    _exportFormatPopup.target = self;
    _exportFormatPopup.action = @selector(actionExportFormatChanged:);
    [cv addSubview:_exportFormatPopup];

    _exportWavModePopup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    _exportWavModePopup.translatesAutoresizingMaskIntoConstraints = NO;
    [_exportWavModePopup addItemsWithTitles:@[ @"Play Loops:", @"Fixed Seconds:" ]];
    [cv addSubview:_exportWavModePopup];

    _exportWavParamField = [NSTextField textFieldWithString:@"1"];
    _exportWavParamField.translatesAutoresizingMaskIntoConstraints = NO;
    [cv addSubview:_exportWavParamField];

    _exportMachinePopup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    _exportMachinePopup.translatesAutoresizingMaskIntoConstraints = NO;
    [_exportMachinePopup addItemsWithTitles:@[ @"NTSC", @"PAL", @"Dual (NTSC + PAL)" ]];
    _exportMachinePopup.hidden = YES;
    [cv addSubview:_exportMachinePopup];

    _exportPalCheck = [NSButton checkboxWithTitle:@"Enable PAL timing" target:nil action:nil];
    _exportPalCheck.translatesAutoresizingMaskIntoConstraints = NO;
    _exportPalCheck.hidden = YES;
    [cv addSubview:_exportPalCheck];

    _exportProgress = [[NSProgressIndicator alloc] initWithFrame:NSZeroRect];
    _exportProgress.translatesAutoresizingMaskIntoConstraints = NO;
    _exportProgress.indeterminate = NO;
    _exportProgress.minValue = 0.0;
    _exportProgress.maxValue = 100.0;
    _exportProgress.hidden = YES;
    [cv addSubview:_exportProgress];

    NSTextField *logLbl = [NSTextField labelWithString:@"Compiler / Export Log:"];
    logLbl.translatesAutoresizingMaskIntoConstraints = NO;
    logLbl.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightSemibold];
    [cv addSubview:logLbl];

    NSScrollView *logScroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    logScroll.translatesAutoresizingMaskIntoConstraints = NO;
    logScroll.hasVerticalScroller = YES;
    logScroll.borderType = NSBezelBorder;
    _exportLogView = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 480, 180)];
    _exportLogView.editable = NO;
    _exportLogView.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    logScroll.documentView = _exportLogView;
    [cv addSubview:logScroll];

    _exportRunBtn = [NSButton buttonWithTitle:@"Choose File & Export..." target:self action:@selector(actionRunExport:)];
    _exportRunBtn.translatesAutoresizingMaskIntoConstraints = NO;
    _exportRunBtn.bezelStyle = NSBezelStyleRounded;
    _exportRunBtn.keyEquivalent = @"\r";
    [cv addSubview:_exportRunBtn];

    _exportCancelRenderBtn = [NSButton buttonWithTitle:@"Stop Render" target:self action:@selector(actionStopWavRender:)];
    _exportCancelRenderBtn.translatesAutoresizingMaskIntoConstraints = NO;
    _exportCancelRenderBtn.bezelStyle = NSBezelStyleRounded;
    _exportCancelRenderBtn.hidden = YES;
    [cv addSubview:_exportCancelRenderBtn];

    NSButton *closeBtn = [NSButton buttonWithTitle:@"Close" target:self action:@selector(actionCloseExport:)];
    closeBtn.translatesAutoresizingMaskIntoConstraints = NO;
    closeBtn.bezelStyle = NSBezelStyleRounded;
    closeBtn.keyEquivalent = @"\033";
    [cv addSubview:closeBtn];

    [NSLayoutConstraint activateConstraints:@[
        [fmtLbl.topAnchor constraintEqualToAnchor:cv.topAnchor constant:18],
        [fmtLbl.leadingAnchor constraintEqualToAnchor:cv.leadingAnchor constant:18],

        [_exportFormatPopup.centerYAnchor constraintEqualToAnchor:fmtLbl.centerYAnchor],
        [_exportFormatPopup.leadingAnchor constraintEqualToAnchor:fmtLbl.trailingAnchor constant:10],
        [_exportFormatPopup.trailingAnchor constraintEqualToAnchor:cv.trailingAnchor constant:-18],

        [_exportWavModePopup.topAnchor constraintEqualToAnchor:_exportFormatPopup.bottomAnchor constant:12],
        [_exportWavModePopup.leadingAnchor constraintEqualToAnchor:fmtLbl.leadingAnchor],
        [_exportWavModePopup.widthAnchor constraintEqualToConstant:150],

        [_exportWavParamField.centerYAnchor constraintEqualToAnchor:_exportWavModePopup.centerYAnchor],
        [_exportWavParamField.leadingAnchor constraintEqualToAnchor:_exportWavModePopup.trailingAnchor constant:10],
        [_exportWavParamField.widthAnchor constraintEqualToConstant:90],

        [_exportMachinePopup.topAnchor constraintEqualToAnchor:_exportFormatPopup.bottomAnchor constant:12],
        [_exportMachinePopup.leadingAnchor constraintEqualToAnchor:fmtLbl.leadingAnchor],
        [_exportMachinePopup.widthAnchor constraintEqualToConstant:200],

        [_exportPalCheck.topAnchor constraintEqualToAnchor:_exportFormatPopup.bottomAnchor constant:14],
        [_exportPalCheck.leadingAnchor constraintEqualToAnchor:fmtLbl.leadingAnchor],

        [_exportProgress.topAnchor constraintEqualToAnchor:_exportWavModePopup.bottomAnchor constant:10],
        [_exportProgress.leadingAnchor constraintEqualToAnchor:fmtLbl.leadingAnchor],
        [_exportProgress.trailingAnchor constraintEqualToAnchor:cv.trailingAnchor constant:-18],

        [logLbl.topAnchor constraintEqualToAnchor:_exportProgress.bottomAnchor constant:10],
        [logLbl.leadingAnchor constraintEqualToAnchor:fmtLbl.leadingAnchor],

        [logScroll.topAnchor constraintEqualToAnchor:logLbl.bottomAnchor constant:6],
        [logScroll.leadingAnchor constraintEqualToAnchor:fmtLbl.leadingAnchor],
        [logScroll.trailingAnchor constraintEqualToAnchor:cv.trailingAnchor constant:-18],
        [logScroll.bottomAnchor constraintEqualToAnchor:_exportRunBtn.topAnchor constant:-14],

        [_exportRunBtn.trailingAnchor constraintEqualToAnchor:cv.trailingAnchor constant:-18],
        [_exportRunBtn.bottomAnchor constraintEqualToAnchor:cv.bottomAnchor constant:-14],

        [_exportCancelRenderBtn.trailingAnchor constraintEqualToAnchor:_exportRunBtn.leadingAnchor constant:-10],
        [_exportCancelRenderBtn.centerYAnchor constraintEqualToAnchor:_exportRunBtn.centerYAnchor],

        [closeBtn.leadingAnchor constraintEqualToAnchor:fmtLbl.leadingAnchor],
        [closeBtn.centerYAnchor constraintEqualToAnchor:_exportRunBtn.centerYAnchor],
    ]];
}

// ============================================================================
// Loading & Refreshing Document UI
// ============================================================================
- (void)showWelcomeMode:(BOOL)welcome {
    _welcomeView.hidden = !welcome;
    _splitView.hidden = welcome;
    if (welcome) {
        _window.title = @"FamiTracker";
        _telemetryLabel.stringValue = @"";
        [_trackPopup removeAllItems];
        [_trackPopup addItemWithTitle:@"No Module Loaded"];
        _trackPopup.enabled = NO;
        [_demoTable reloadData];
    }
}

- (void)openFTMPath:(const std::string &)path autoPlay:(BOOL)autoPlay {
    std::string err;
    if (!_host.LoadFTM(path, &err)) {
        NSAlert *alert = [[NSAlert alloc] init];
        alert.alertStyle = NSAlertStyleWarning;
        alert.messageText = @"Could not open FamiTracker module";
        alert.informativeText = NSStringFromLegacy(err.c_str());
        [alert runModal];
        return;
    }

    _hasLoadedFile = YES;
    _viewFrame = 0;
    _viewRow = 0;
    _lastSyncedFrame = -1;
    _lastSyncedRow = -1;
    [self showWelcomeMode:NO];
    [self refreshDocumentViews];

    _statusLabel.stringValue = [NSString stringWithFormat:@"Loaded: %@",
                                NSStringFromLegacy(fs::path(path).filename().c_str())];

    if (autoPlay) {
        _host.Play(0, true);
    }
}

- (void)refreshDocumentViews {
    if (!_hasLoadedFile || !_host.IsLoaded()) return;
    CFamiTrackerDoc *doc = _host.GetDocument();

    // Window title
    NSString *title = NSStringFromLegacy(doc->GetSongName()[0] ? doc->GetSongName() : doc->GetTitle().GetString());
    _window.title = [NSString stringWithFormat:@"%@ [%s] — FamiTracker", title, ChipDisplayName(doc->GetExpansionChip())];

    // Track selector
    [_trackPopup removeAllItems];
    unsigned int tc = doc->GetTrackCount();
    for (unsigned int t = 0; t < tc; ++t) {
        NSString *tName = [NSString stringWithFormat:@"#%u: %@", t + 1, NSStringFromLegacy(doc->GetTrackTitle(t).GetString())];
        [_trackPopup addItemWithTitle:tName];
    }
    _trackPopup.enabled = YES;
    [_trackPopup selectItemAtIndex:_host.GetSelectedTrack()];

    // Sidebar song info
    _songTitleLabel.stringValue = title.length ? title : @"(Untitled)";
    NSString *artist = NSStringFromLegacy(doc->GetSongArtist());
    _songAuthorLabel.stringValue = artist.length ? [NSString stringWithFormat:@"By %@", artist] : @"";
    _songMetaLabel.stringValue = [NSString stringWithFormat:@"%s • %s %dHz • %d ch",
                                  ChipDisplayName(doc->GetExpansionChip()),
                                  doc->GetMachine() == NTSC ? "NTSC" : "PAL",
                                  doc->GetFrameRate(),
                                  doc->GetChannelCount()];

    // Used instruments & samples lists
    _usedInstruments.clear();
    for (int i = 0; i < MAX_INSTRUMENTS; ++i) {
        if (doc->IsInstrumentUsed(i)) _usedInstruments.push_back(i);
    }
    _usedSamples.clear();
    for (int i = 0; i < MAX_DSAMPLES; ++i) {
        if (doc->IsSampleUsed(i)) _usedSamples.push_back(i);
    }

    _sampleSummaryLabel.stringValue = [NSString stringWithFormat:@"%zu DPCM samples (%.1f kB)",
                                       _usedSamples.size(), doc->GetTotalSampleSize() / 1024.0];

    // Audio / Info tab
    _propsLabel.stringValue = [NSString stringWithFormat:
                               @"Title: %@\nAuthor: %@\nCopyright: %@\nExpansion: %s\nMachine: %s (%d Hz)\nChannels: %d  |  Tracks: %u\nVibrato: %s",
                               title,
                               NSStringFromLegacy(doc->GetSongArtist()),
                               NSStringFromLegacy(doc->GetSongCopyright()),
                               ChipDisplayName(doc->GetExpansionChip()),
                               doc->GetMachine() == NTSC ? "NTSC" : "PAL",
                               doc->GetFrameRate(),
                               doc->GetChannelCount(),
                               doc->GetTrackCount(),
                               doc->GetVibratoStyle() == VIBRATO_NEW ? "New (Up/Down)" : "Old (Up)"];
    _commentsTextView.string = NSStringFromLegacy(doc->GetComment().GetString());

    // Refresh tables & pattern grid
    [_frameTable reloadData];
    [_instTable reloadData];
    [_sampleTable reloadData];

    if (!_usedInstruments.empty()) {
        [_instTable selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
        [self updateInstrumentGraphsForIndex:_usedInstruments[0]];
    } else {
        _instInfoLabel.stringValue = @"No instruments in module.";
        [_graph1 setTitle:@"" values:{} minVal:0 maxVal:15 lineMode:NO];
        [_graph2 setTitle:@"" values:{} minVal:0 maxVal:15 lineMode:NO];
        [_graph3 setTitle:@"" values:{} minVal:0 maxVal:15 lineMode:NO];
    }

    _patternHeader.viewFrame = _viewFrame;
    _patternGrid.viewFrame = _viewFrame;
    _patternGrid.selectedRow = _viewRow;
    [_patternGrid updateContentSize];
    [_patternHeader setNeedsDisplay:YES];
}

- (void)updateInstrumentGraphsForIndex:(int)instIdx {
    if (!_hasLoadedFile || !_host.IsLoaded()) return;
    CFamiTrackerDoc *doc = _host.GetDocument();
    if (!doc->IsInstrumentUsed(instIdx)) return;
    CInstrument *inst = doc->GetInstrument(instIdx);
    if (!inst) return;

    _instInfoLabel.stringValue = [NSString stringWithFormat:@"Instrument %02X [%s]: %@",
                                  instIdx, InstTypeName(inst->GetType()), NSStringFromLegacy(inst->GetName())];

    FTGraphPlotView *plots[3] = { _graph1, _graph2, _graph3 };
    int plotCursor = 0;

    auto pushSeq = [&](const char *name, const CSequence *seq, float minV, float maxV) {
        if (plotCursor >= 3 || !seq || seq->GetItemCount() == 0) return;
        std::vector<float> vals(seq->GetItemCount());
        for (unsigned int i = 0; i < seq->GetItemCount(); ++i) {
            vals[i] = static_cast<float>(seq->GetItem(i));
        }
        NSString *t = [NSString stringWithFormat:@"%s (%u pts, loop=%d)", name, seq->GetItemCount(), seq->GetLoopPoint()];
        [plots[plotCursor++] setTitle:t values:vals minVal:minV maxVal:maxV lineMode:NO];
    };

    auto pushChipSeqs = [&](auto *typed, int chipType) {
        static const char *NAMES[] = { "Volume", "Arpeggio", "Pitch", "Hi-Pitch", "Duty/Wave" };
        static const float MINV[] = { 0, -24, -64, -64, 0 };
        static const float MAXV[] = { 15, 24, 64, 64, 15 };
        for (int s = 0; s < SEQ_COUNT && plotCursor < 3; ++s) {
            if (typed->GetSeqEnable(s)) {
                const CSequence *seq = doc->GetSequence(chipType, typed->GetSeqIndex(s), s);
                pushSeq(NAMES[s], seq, MINV[s], MAXV[s]);
            }
        }
    };

    switch (inst->GetType()) {
        case INST_2A03:
            pushChipSeqs(static_cast<CInstrument2A03 *>(inst), INST_2A03);
            break;
        case INST_VRC6:
            pushChipSeqs(static_cast<CInstrumentVRC6 *>(inst), INST_VRC6);
            break;
        case INST_VRC7: {
            auto *iv = static_cast<CInstrumentVRC7 *>(inst);
            _instInfoLabel.stringValue = [NSString stringWithFormat:@"Instrument %02X [VRC7]: %@\nFM Patch #%u",
                                          instIdx, NSStringFromLegacy(inst->GetName()), iv->GetPatch()];
            break;
        }
        case INST_FDS: {
            auto *ifds = static_cast<CInstrumentFDS *>(inst);
            std::vector<float> wave(64);
            for (int k = 0; k < 64; ++k) wave[k] = static_cast<float>(ifds->GetSample(k));
            [plots[plotCursor++] setTitle:@"FDS 64-Step Waveform" values:wave minVal:0 maxVal:63 lineMode:YES];
            pushSeq("Volume", ifds->GetVolumeSeq(), 0, 32);
            pushSeq("Arpeggio", ifds->GetArpSeq(), -24, 24);
            break;
        }
        case INST_N163: {
            auto *in163 = static_cast<CInstrumentN163 *>(inst);
            int ws = std::clamp(in163->GetWaveSize(), 4, 32);
            std::vector<float> wave(ws);
            for (int k = 0; k < ws; ++k) wave[k] = static_cast<float>(in163->GetSample(0, k));
            NSString *wt = [NSString stringWithFormat:@"N163 Wave 0 (%d pts, %d waves)", ws, in163->GetWaveCount()];
            [plots[plotCursor++] setTitle:wt values:wave minVal:0 maxVal:15 lineMode:NO];
            pushChipSeqs(in163, INST_N163);
            break;
        }
        case INST_S5B:
            pushChipSeqs(static_cast<CInstrumentS5B *>(inst), INST_S5B);
            break;
        default:
            break;
    }

    while (plotCursor < 3) {
        [plots[plotCursor++] setTitle:@"" values:{} minVal:0 maxVal:15 lineMode:NO];
    }

    inst->Release();
}

// ============================================================================
// 60 Hz UI Refresh Tick
// ============================================================================
- (void)onUITick:(NSTimer *)timer {
    (void)timer;
    [_visualizer setNeedsDisplay:YES];

    // Async WAV render progress
    bool rendering = _host.IsRenderingWAV();
    if (rendering) {
        int frame = 0, timeSec = 0, totalFrames = 1, row = 0, rowCount = 1;
        bool active = false;
        _host.GetSoundGen()->GetRenderStat(frame, timeSec, active, totalFrames, row, rowCount);
        double pct = 0.0;
        if (_exportWavModePopup.indexOfSelectedItem == 1 && totalFrames > 0) {
            pct = 100.0 * static_cast<double>(_host.GetSoundGen()->GetPlayerTicks()) / static_cast<double>(totalFrames);
        } else if (rowCount > 0) {
            pct = 100.0 * static_cast<double>(row) / static_cast<double>(rowCount);
        }
        _exportProgress.doubleValue = std::clamp(pct, 0.0, 100.0);
    } else if (_wasRenderingWAV) {
        _exportProgress.doubleValue = 100.0;
        _exportProgress.hidden = YES;
        _exportCancelRenderBtn.hidden = YES;
        _exportRunBtn.enabled = YES;
        NSString *doneMsg = [NSString stringWithFormat:@"WAV export completed: %@\n", NSStringFromLegacy(_lastExportPath.c_str())];
        _exportLogView.string = [_exportLogView.string stringByAppendingString:doneMsg];
        _statusLabel.stringValue = [NSString stringWithFormat:@"Exported: %@",
                                    NSStringFromLegacy(fs::path(_lastExportPath).filename().c_str())];
    }
    _wasRenderingWAV = rendering;

    if (!_hasLoadedFile || !_host.IsLoaded()) return;

    CFamiTrackerDoc *doc = _host.GetDocument();
    CSoundGen *sg = _host.GetSoundGen();
    bool playing = _host.IsPlaying();

    // Update Play/Stop toolbar button appearance
    NSString *wantTitle = playing ? @"Stop" : @"Play";
    if (![_playStopBtn.title isEqualToString:wantTitle]) {
        _playStopBtn.title = wantTitle;
        if (@available(macOS 11.0, *)) {
            _playStopBtn.image = [NSImage imageWithSystemSymbolName:(playing ? @"stop.fill" : @"play.fill")
                                           accessibilityDescription:wantTitle];
        }
    }

    int track = _host.GetSelectedTrack();
    int curFrame = playing ? sg->GetPlayerFrame() : _viewFrame;
    int curRow = playing ? sg->GetPlayerRow() : _viewRow;

    if (playing) {
        [_patternHeader setNeedsDisplay:YES];
        if (_followMode && (curFrame != _lastSyncedFrame || curRow != _lastSyncedRow)) {
            if (curFrame != _viewFrame) {
                _viewFrame = curFrame;
                _patternHeader.viewFrame = curFrame;
                _patternGrid.viewFrame = curFrame;
                [_frameTable selectRowIndexes:[NSIndexSet indexSetWithIndex:curFrame] byExtendingSelection:NO];
                [_frameTable scrollRowToVisible:curFrame];
            }
            _viewRow = curRow;
            _patternGrid.selectedRow = curRow;
            [_patternGrid scrollToRowCentered:curRow];
            [_patternGrid setNeedsDisplay:YES];
            _lastSyncedFrame = curFrame;
            _lastSyncedRow = curRow;
        } else if (curRow != _lastSyncedRow || curFrame != _lastSyncedFrame) {
            [_patternGrid setNeedsDisplay:YES];
            _lastSyncedFrame = curFrame;
            _lastSyncedRow = curRow;
        }
    }

    _telemetryLabel.stringValue = [NSString stringWithFormat:@"Frame %02X/%02X  |  Row %02X  |  Spd %u  Tmp %u (%.1f BPM)",
                                   curFrame, doc->GetFrameCount(track),
                                   curRow,
                                   doc->GetSongSpeed(track),
                                   doc->GetSongTempo(track),
                                   playing ? sg->GetTempo() : static_cast<float>(doc->GetSongTempo(track))];
}

- (void)onPatternScrollBoundsChanged:(NSNotification *)note {
    (void)note;
    _patternHeader.scrollX = _patternScroll.documentVisibleRect.origin.x;
    [_patternHeader setNeedsDisplay:YES];
}

// ============================================================================
// FTPatternViewDelegate
// ============================================================================
- (void)patternViewDidSelectRow:(int)row {
    _viewRow = row;
    _host.GetView()->SetSelectedFrame(_viewFrame);
    _host.GetView()->SetSelectedRow(row);
}

- (void)patternViewDidDoubleClickRow:(int)row {
    _viewRow = row;
    _host.PlayFromCursor(_host.GetSelectedTrack(), _viewFrame, row);
}

// ============================================================================
// NSTableViewDataSource & NSTableViewDelegate
// ============================================================================
- (NSInteger)numberOfRowsInTableView:(NSTableView *)tableView {
    if (tableView == _demoTable) return static_cast<NSInteger>(_demoSongs.size());
    if (!_hasLoadedFile || !_host.IsLoaded()) return 0;
    CFamiTrackerDoc *doc = _host.GetDocument();
    if (tableView == _frameTable) return static_cast<NSInteger>(doc->GetFrameCount(_host.GetSelectedTrack()));
    if (tableView == _instTable) return static_cast<NSInteger>(_usedInstruments.size());
    if (tableView == _sampleTable) return static_cast<NSInteger>(_usedSamples.size());
    return 0;
}

- (NSView *)tableView:(NSTableView *)tableView viewForTableColumn:(NSTableColumn *)tableColumn row:(NSInteger)row {
    NSTextField *tf = [tableView makeViewWithIdentifier:tableColumn.identifier owner:self];
    if (!tf) {
        tf = [NSTextField labelWithString:@""];
        tf.identifier = tableColumn.identifier;
        tf.lineBreakMode = NSLineBreakByTruncatingTail;
    }

    if (tableView == _demoTable) {
        const auto &d = _demoSongs[static_cast<size_t>(row)];
        if ([tableColumn.identifier isEqualToString:@"chip"]) {
            tf.stringValue = NSStringFromLegacy(d.chip.c_str());
            tf.font = [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightSemibold];
            tf.textColor = [NSColor systemGreenColor];
        } else {
            tf.stringValue = NSStringFromLegacy(d.name.c_str());
            tf.font = [NSFont systemFontOfSize:12.5];
            tf.textColor = [NSColor labelColor];
        }
        return tf;
    }

    if (!_hasLoadedFile || !_host.IsLoaded()) return tf;
    CFamiTrackerDoc *doc = _host.GetDocument();

    if (tableView == _frameTable) {
        int track = _host.GetSelectedTrack();
        int nch = doc->GetChannelCount();
        std::string s;
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%02X: ", static_cast<int>(row));
        s += buf;
        for (int c = 0; c < nch; ++c) {
            std::snprintf(buf, sizeof(buf), "%02X ", doc->GetPatternAtFrame(track, static_cast<int>(row), c));
            s += buf;
        }
        tf.stringValue = [NSString stringWithUTF8String:s.c_str()];
        tf.font = [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightRegular];
        tf.textColor = [NSColor labelColor];
        return tf;
    }

    if (tableView == _instTable) {
        int idx = _usedInstruments[static_cast<size_t>(row)];
        CInstrument *inst = doc->GetInstrument(idx);
        if (inst) {
            tf.stringValue = [NSString stringWithFormat:@"%02X [%s] %@",
                              idx, InstTypeName(inst->GetType()), NSStringFromLegacy(inst->GetName())];
            inst->Release();
        }
        tf.font = [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightRegular];
        return tf;
    }

    if (tableView == _sampleTable) {
        int idx = _usedSamples[static_cast<size_t>(row)];
        const CDSample *smp = doc->GetSample(idx);
        if (smp) {
            tf.stringValue = [NSString stringWithFormat:@"%02X: %@ (%u B)",
                              idx, NSStringFromLegacy(smp->GetName()), smp->GetSize()];
        }
        tf.font = [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightRegular];
        return tf;
    }

    return tf;
}

- (void)tableViewSelectionDidChange:(NSNotification *)notification {
    NSTableView *tv = notification.object;
    NSInteger row = tv.selectedRow;
    if (row < 0) return;

    if (tv == _frameTable && _hasLoadedFile) {
        int f = static_cast<int>(row);
        if (f != _viewFrame) {
            _viewFrame = f;
            _viewRow = 0;
            _patternHeader.viewFrame = f;
            _patternGrid.viewFrame = f;
            _patternGrid.selectedRow = 0;
            _host.GetView()->SetSelectedFrame(f);
            _host.GetView()->SetSelectedRow(0);
            if (_host.IsPlaying() && !_followMode) {
                _host.GetSoundGen()->MoveToFrame(f);
            }
            [_patternHeader setNeedsDisplay:YES];
            [_patternGrid setNeedsDisplay:YES];
        }
    } else if (tv == _instTable && row < static_cast<NSInteger>(_usedInstruments.size())) {
        int idx = _usedInstruments[static_cast<size_t>(row)];
        _host.GetMainFrame()->SetSelectedInstrument(idx);
        [self updateInstrumentGraphsForIndex:idx];
    }
}

// ============================================================================
// Actions
// ============================================================================
- (void)actionOpenFile:(id)sender {
    (void)sender;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.allowsMultipleSelection = NO;
    if (@available(macOS 11.0, *)) {
        UTType *ftmType = [UTType typeWithFilenameExtension:@"ftm"];
        if (ftmType) panel.allowedContentTypes = @[ ftmType ];
    }
    [panel beginSheetModalForWindow:_window completionHandler:^(NSModalResponse result) {
        if (result == NSModalResponseOK && panel.URL) {
            [self openFTMPath:[panel.URL.path UTF8String] autoPlay:NO];
        }
    }];
}

- (void)actionOpenDemoFromMenu:(NSMenuItem *)sender {
    NSInteger idx = sender.tag;
    if (idx >= 0 && idx < static_cast<NSInteger>(_demoSongs.size())) {
        [self openFTMPath:_demoSongs[static_cast<size_t>(idx)].path autoPlay:NO];
    }
}

- (void)actionDemoLoadSelected:(id)sender {
    (void)sender;
    NSInteger row = _demoTable.selectedRow;
    if (row >= 0 && row < static_cast<NSInteger>(_demoSongs.size())) {
        [self openFTMPath:_demoSongs[static_cast<size_t>(row)].path autoPlay:NO];
    }
}

- (void)actionDemoTableDoubleClick:(id)sender {
    (void)sender;
    NSInteger row = _demoTable.selectedRow;
    if (row >= 0 && row < static_cast<NSInteger>(_demoSongs.size())) {
        [self openFTMPath:_demoSongs[static_cast<size_t>(row)].path autoPlay:YES];
    }
}

- (void)actionFrameTableDoubleClick:(id)sender {
    (void)sender;
    NSInteger row = _frameTable.selectedRow;
    if (row >= 0 && _hasLoadedFile) {
        _viewFrame = static_cast<int>(row);
        _viewRow = 0;
        _host.PlayFromCursor(_host.GetSelectedTrack(), _viewFrame, 0);
    }
}

- (void)actionCloseModule:(id)sender {
    (void)sender;
    _host.UnloadDocument();
    _hasLoadedFile = NO;
    [self showWelcomeMode:YES];
    _statusLabel.stringValue = @"Closed module.";
}

- (void)actionTogglePlay:(id)sender {
    (void)sender;
    if (!_hasLoadedFile) return;
    if (_host.IsPlaying()) _host.Stop();
    else _host.Play(_host.GetSelectedTrack(), true);
}

- (void)actionPlayFromStart:(id)sender {
    (void)sender;
    if (!_hasLoadedFile) return;
    _host.Play(_host.GetSelectedTrack(), true);
}

- (void)actionPlayFromCursor:(id)sender {
    (void)sender;
    if (!_hasLoadedFile) return;
    _host.PlayFromCursor(_host.GetSelectedTrack(), _viewFrame, _viewRow);
}

- (void)actionRepeatPattern:(id)sender {
    (void)sender;
    if (!_hasLoadedFile) return;
    _host.PlayRepeatPattern(_host.GetSelectedTrack(), _viewFrame);
}

- (void)actionStop:(id)sender {
    (void)sender;
    _host.Stop();
}

- (void)actionUnmuteAll:(id)sender {
    (void)sender;
    _host.GetView()->UnmuteAllChannels();
    [_patternHeader setNeedsDisplay:YES];
    [_patternGrid setNeedsDisplay:YES];
}

- (void)actionTrackChanged:(NSPopUpButton *)sender {
    if (!_hasLoadedFile) return;
    int t = static_cast<int>(sender.indexOfSelectedItem);
    _host.SelectTrack(t);
    _viewFrame = 0;
    _viewRow = 0;
    _lastSyncedFrame = -1;
    _lastSyncedRow = -1;
    [_frameTable reloadData];
    _patternHeader.viewFrame = 0;
    _patternGrid.viewFrame = 0;
    _patternGrid.selectedRow = 0;
    [_patternGrid updateContentSize];
    [_patternHeader setNeedsDisplay:YES];
}

- (void)actionToggleFollow:(id)sender {
    if (sender == _followCheckbox) {
        _followMode = (_followCheckbox.state == NSControlStateValueOn);
    } else {
        _followMode = !_followMode;
        _followCheckbox.state = _followMode ? NSControlStateValueOn : NSControlStateValueOff;
    }
    _followMenuItem.state = _followMode ? NSControlStateValueOn : NSControlStateValueOff;
}

- (void)actionToggleHexRows:(id)sender {
    (void)sender;
    _hexRows = !_hexRows;
    _hexMenuItem.state = _hexRows ? NSControlStateValueOn : NSControlStateValueOff;
    _patternGrid.hexRows = _hexRows;
    [_patternGrid setNeedsDisplay:YES];
}

- (void)actionSelectScheme:(NSMenuItem *)sender {
    _colorSchemeIdx = static_cast<int>(sender.tag);
    for (int i = 0; i < 3; ++i) {
        _schemeItems[i].state = (i == _colorSchemeIdx) ? NSControlStateValueOn : NSControlStateValueOff;
    }
    _patternGrid.colorSchemeIdx = _colorSchemeIdx;
    [_patternGrid setNeedsDisplay:YES];
}

- (void)actionPreviewSample:(id)sender {
    (void)sender;
    if (!_hasLoadedFile) return;
    NSInteger row = _sampleTable.selectedRow;
    if (row < 0 && !_usedSamples.empty()) row = 0;
    if (row >= 0 && row < static_cast<NSInteger>(_usedSamples.size())) {
        CDSample *smp = _host.GetDocument()->GetSample(_usedSamples[static_cast<size_t>(row)]);
        if (smp && smp->GetSize() > 0) {
            _host.GetSoundGen()->PreviewSample(smp, 0, 15);
        }
    }
}

- (void)actionAudioSliderChanged:(id)sender {
    (void)sender;
    _volValLabel.stringValue = [NSString stringWithFormat:@"%d", _volSlider.intValue];
    _bassValLabel.stringValue = [NSString stringWithFormat:@"%d", _bassSlider.intValue];
    _trebleValLabel.stringValue = [NSString stringWithFormat:@"%d", _trebleSlider.intValue];
    _dampValLabel.stringValue = [NSString stringWithFormat:@"%d", _dampSlider.intValue];
}

- (void)actionApplyAudioSettings:(id)sender {
    (void)sender;
    CSettings *s = theApp.GetSettings();
    s->Sound.iMixVolume = _volSlider.intValue;
    s->Sound.iBassFilter = _bassSlider.intValue;
    s->Sound.iTrebleFilter = _trebleSlider.intValue;
    s->Sound.iTrebleDamping = _dampSlider.intValue;
    theApp.GetSoundGenerator()->LoadSettings();
    _statusLabel.stringValue = @"Applied audio filter & volume settings.";
}

// ============================================================================
// Export Sheet Actions
// ============================================================================
- (void)actionShowExport:(id)sender {
    (void)sender;
    if (!_hasLoadedFile) return;
    [self actionExportFormatChanged:_exportFormatPopup];
    [_window beginSheet:_exportPanel completionHandler:nil];
}

- (void)actionExportFormatChanged:(id)sender {
    (void)sender;
    NSInteger fmt = _exportFormatPopup.indexOfSelectedItem;
    _exportWavModePopup.hidden = (fmt != 0);
    _exportWavParamField.hidden = (fmt != 0);
    _exportMachinePopup.hidden = (fmt != 1);
    _exportPalCheck.hidden = !(fmt == 2 || fmt == 3);
}

- (void)actionRunExport:(id)sender {
    (void)sender;
    if (!_hasLoadedFile) return;
    static const char *EXTS[] = { "wav", "nsf", "nes", "prg", "bin", "asm", "txt" };
    NSInteger fmt = _exportFormatPopup.indexOfSelectedItem;
    const char *ext = EXTS[std::clamp<NSInteger>(fmt, 0, 6)];

    NSSavePanel *sp = [NSSavePanel savePanel];
    std::string stem = fs::path(_host.GetLoadedFilePath()).stem().string();
    sp.nameFieldStringValue = [NSString stringWithFormat:@"%@.%s", NSStringFromLegacy(stem.c_str()), ext];
    if (@available(macOS 11.0, *)) {
        UTType *ut = [UTType typeWithFilenameExtension:[NSString stringWithUTF8String:ext]];
        if (ut) sp.allowedContentTypes = @[ ut ];
    }

    [sp beginSheetModalForWindow:_exportPanel completionHandler:^(NSModalResponse res) {
        if (res != NSModalResponseOK || !sp.URL) return;
        std::string outPath = [sp.URL.path UTF8String];
        self->_lastExportPath = outPath;

        std::string log;
        bool ok = false;
        int track = self->_host.GetSelectedTrack();

        if (fmt == 0) {
            bool useTime = (self->_exportWavModePopup.indexOfSelectedItem == 1);
            int param = std::max(1, self->_exportWavParamField.intValue);
            std::string err;
            if (self->_host.StartAsyncWAVExport(outPath, track, useTime, param, &err)) {
                self->_exportLogView.string = [NSString stringWithFormat:@"Rendering WAV to %@...\n", NSStringFromLegacy(outPath.c_str())];
                self->_exportProgress.doubleValue = 0.0;
                self->_exportProgress.hidden = NO;
                self->_exportCancelRenderBtn.hidden = NO;
                self->_exportRunBtn.enabled = NO;
                self->_statusLabel.stringValue = @"Rendering WAV...";
            } else {
                self->_exportLogView.string = [NSString stringWithFormat:@"Error: %@\n", NSStringFromLegacy(err.c_str())];
            }
            return;
        } else if (fmt == 1) {
            ok = self->_host.ExportNSF(outPath, static_cast<int>(self->_exportMachinePopup.indexOfSelectedItem), &log);
        } else if (fmt == 2) {
            ok = self->_host.ExportNES(outPath, self->_exportPalCheck.state == NSControlStateValueOn, &log);
        } else if (fmt == 3) {
            ok = self->_host.ExportPRG(outPath, self->_exportPalCheck.state == NSControlStateValueOn, &log);
        } else if (fmt == 4) {
            ok = self->_host.ExportBIN(outPath, outPath + ".dmc", &log);
        } else if (fmt == 5) {
            ok = self->_host.ExportASM(outPath, &log);
        } else if (fmt == 6) {
            ok = self->_host.ExportTXT(outPath, &log);
        }

        self->_exportLogView.string = NSStringFromLegacy(log.c_str());
        self->_statusLabel.stringValue = ok
            ? [NSString stringWithFormat:@"Exported: %@", NSStringFromLegacy(fs::path(outPath).filename().c_str())]
            : @"Export failed (see log).";
    }];
}

- (void)actionStopWavRender:(id)sender {
    (void)sender;
    _host.StopAsyncWAVExport();
    _exportLogView.string = [_exportLogView.string stringByAppendingString:@"WAV render cancelled.\n"];
}

- (void)actionCloseExport:(id)sender {
    (void)sender;
    if (_host.IsRenderingWAV()) return;
    [_window endSheet:_exportPanel];
}

- (void)actionAbout:(id)sender {
    (void)sender;
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"FamiTracker v0.4.6 — Native macOS Port";
    alert.informativeText = @"Original FamiTracker (C) 2005–2015 Jonathan Liss (GPLv2).\n\nNative Cocoa / AppKit macOS interface powered by the original FamiTracker C++ NES sound engine (2A03, VRC6, VRC7, FDS, MMC5, N163, S5B) and NSF/NES/WAV/ASM/TXT exporters.";
    [alert runModal];
}

@end

// ============================================================================
// Entry Point
// ============================================================================
int main(int argc, const char *argv[]) {
    @autoreleasepool {
        std::string startupFile;
        if (argc >= 2 && argv[1] && argv[1][0] && argv[1][0] != '-') {
            startupFile = argv[1];
        }
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        FTAppDelegate *delegate = [[FTAppDelegate alloc] initWithStartupFile:startupFile];
        app.delegate = delegate;
        [app run];
    }
    return 0;
}
