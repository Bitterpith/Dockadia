#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "page_palette.hpp"

#include <dwmapi.h>
#include <numbers>
#include <string_view>

namespace dockadia {
namespace {

constexpr int SampleWidth = 80, SampleHeight = 32;
constexpr int SeamWidth = static_cast<int>(SeamColors{}.size()) * 8, SeamHeight = 8;
constexpr int HueCount = 18;
using SampleColors = std::array<Oklab, SampleWidth*SampleHeight>;

struct ColorCluster {
    Oklab sum{};
    float weight{};

    void Add(Oklab color, float amount) {
        sum.l += color.l*amount;
        sum.a += color.a*amount;
        sum.b += color.b*amount;
        weight += amount;
    }

    Oklab Mean() const { return weight > 0.f ? Oklab{sum.l/weight, sum.a/weight, sum.b/weight} : Oklab{}; }
};

template <int Width, int Height>
Oklab SurfaceColor(const std::array<Oklab, Width * Height>& samples, int first, int last, int firstRow,
                   int rowStep, int columnStep, float radius, int lastRow = Height, float nearBias = 3.f,
                   std::span<const bool> validColumns = {}) {
    // Estimate the dominant surface near the seam. Text, controls and artwork that
    // differ from that surface do not enter its average.
    ColorCluster best;
    for (int seedY = firstRow; seedY < lastRow; seedY += rowStep) {
        for (int seedX = first; seedX < last; seedX += columnStep) {
            if (!validColumns.empty() && !validColumns[seedX]) continue;
            const auto seed = samples[seedY*Width + seedX];
            ColorCluster cluster;
            for (int y = firstRow; y < lastRow; ++y) {
                const float proximity = 1.f + nearBias*(y-firstRow)/std::max(1,lastRow-firstRow-1);
                for (int x = first; x < last; ++x) {
                    if (!validColumns.empty() && !validColumns[x]) continue;
                    const auto color = samples[y*Width + x];
                    const float affinity = 1.f - ColorDistanceSquared(color,seed)/(radius*radius);
                    if (affinity > 0.f) cluster.Add(color,affinity*proximity);
                }
            }
            if (cluster.weight > best.weight) best = cluster;
        }
    }
    return best.Mean();
}

void ReadAccents(PageColors& page, std::span<const Oklab> samples) {
    // Score accents by how much of the view their hue occupies and by useful chroma.
    // Spread samples over adjacent hue bins so small changes cannot swap an accent abruptly.
    std::array<ColorCluster, HueCount> hues{};
    for (const auto color : samples) {
        if (color.l < .19f || Chroma(color) < .023f) continue;
        constexpr float tau = 2.f*std::numbers::pi_v<float>;
        const float position = (std::atan2(color.b,color.a)/tau + 1.f)*HueCount;
        const int bin = static_cast<int>(position);
        const float fraction = position-bin;
        hues[bin%HueCount].Add(color,1.f-fraction);
        hues[(bin+1)%HueCount].Add(color,fraction);
    }

    const auto accent = [&](int avoid) {
        int result = -1;
        float best{};
        for (int i = 0; i < HueCount; ++i) {
            const int distance = std::abs(i-avoid);
            if (avoid >= 0 && std::min(distance,HueCount-distance) < 3) continue;
            const auto& cluster = hues[i];
            if (cluster.weight < samples.size()*.025f) continue;
            const float score = cluster.weight*(.65f + std::min(.70f,5.f*Chroma(cluster.Mean())));
            if (score > best) {
                best = score;
                result = i;
            }
        }
        return result;
    };
    const int primary = accent(-1), secondary = accent(primary);
    if (primary >= 0) page.primary = hues[primary].Mean();
    page.secondary = secondary >= 0 ? hues[secondary].Mean() : page.primary;
}

float ColorSupport(Oklab color, Oklab reference) {
    const float distance = std::sqrt(ColorDistanceSquared(color,reference));
    return 1.f - PageEase((distance - .025f)/.085f);
}

Oklab ColumnSurface(const SampleColors& samples, int first, int last, Oklab shared) {
    constexpr float radius = .055f;
    ColorCluster best;
    float bestScore = -1.f;
    const auto consider = [&](Oklab seed) {
        ColorCluster cluster;
        float minimum = 1.f;
        constexpr int bandCount = 6;
        for (int band = 0; band < bandCount; ++band) {
            const int top = band*SampleHeight/bandCount, bottom = (band+1)*SampleHeight/bandCount;
            float coverage = 0.f;
            for (int y = top; y < bottom; ++y) {
                for (int x = first; x < last; ++x) {
                    const auto color = samples[y*SampleWidth+x];
                    const float affinity = 1.f - ColorDistanceSquared(color,seed)/(radius*radius);
                    if (affinity > 0.f) {
                        cluster.Add(color,affinity);
                        coverage += affinity;
                    }
                }
            }
            minimum = std::min(minimum, coverage/((last-first)*(bottom-top)));
        }
        const float area = cluster.weight/((last-first)*SampleHeight);
        const float acrossPage = std::max(0.f, 1.f - ColorDistanceSquared(seed,shared)/(.065f*.065f));
        // Trust areas that persist through the column, or agree with colour
        // seen across the page in the spaces between unrelated content.
        const float score = .56f*area + .44f*minimum + .44f*acrossPage;
        if (score > bestScore) {
            bestScore = score;
            best = cluster;
        }
    };
    consider(shared);
    for (int y = 0; y < SampleHeight; y += 2)
        for (int x = first; x < last; x += 2)
            consider(samples[y*SampleWidth+x]);
    return best.weight > 0.f ? best.Mean() : shared;
}

using SeamSources = std::array<HWND, SeamColors{}.size()>;

PageColors ReadTaskbarColors(std::span<const std::uint32_t> pixels, std::span<const std::uint32_t> edgePixels,
                           const SeamSources& sources = {}, std::span<const bool> blocked = {},
                           const PageColors* previous = nullptr, const SeamSources* previousSources = nullptr) {
    const auto obscured = [&](int column) { return !blocked.empty() && blocked[column]; };
    SampleColors samples;
    std::array<Oklab, SeamWidth * SeamHeight> edgeSamples;
    std::transform(pixels.begin(), pixels.end(), samples.begin(), ToOklab);
    std::transform(edgePixels.begin(), edgePixels.end(), edgeSamples.begin(), ToOklab);

    constexpr int count = static_cast<int>(SeamColors{}.size());
    constexpr int step = SeamWidth / count;
    SeamColors backgrounds, edges, sharedColors;
    std::array<float, count> gradients{};
    for (int i = 0; i < count; ++i) {
        if (obscured(i)) continue;
        int found = 0;
        while (found < i && (obscured(found) || sources[found] != sources[i])) ++found;
        if (found < i) {
            sharedColors[i] = sharedColors[found];
        } else {
            std::array<bool, SampleWidth> valid{};
            for (int x = 0; x < SampleWidth; ++x)
                valid[x] = !obscured(std::min(count-1, ((x+1)*count-1)/SampleWidth)) &&
                           sources[std::min(count-1, ((x+1)*count-1)/SampleWidth)] == sources[i];
            sharedColors[i] = SurfaceColor<SampleWidth, SampleHeight>(samples, 0, SampleWidth, 0, 3, 3, .065f,
                                                                     SampleHeight, 0.f, valid);
        }
        const int first = i*SampleWidth/count;
        const int last = (i+1)*SampleWidth/count;
        const auto background = backgrounds[i] = ColumnSurface(samples, first, last, sharedColors[i]);
        const auto edge = edges[i] = SurfaceColor<SeamWidth, SeamHeight>(edgeSamples, i*step, (i+1)*step, 0, 2, 2, .054f);
        std::array<Oklab, 3> bands;
        for (int band = 0; band < 3; ++band) {
            bands[band] = SurfaceColor<SampleWidth, SampleHeight>(samples, first, last, band*SampleHeight/3, 2, 2,
                                                                 .055f, (band+1)*SampleHeight/3, 0.f);
        }

        const auto [upper, middle, lower] = bands;
        const auto continuation = MixOklab(upper,middle,2.f);
        // An edge colour far from the base can still extend a gentle gradient.
        const float backed = std::max({ColorSupport(upper,background), ColorSupport(middle,background),
                                       ColorSupport(lower,background)});
        gradients[i] = backed*ColorSupport(lower,continuation)*ColorSupport(edge,lower);
    }

    PageColors page;
    auto& seam = page.seam.emplace();
    SeamColors accents;
    for (int i = 0; i < count; ++i) {
        if (obscured(i)) continue;
        const auto background = backgrounds[i], edge = edges[i];
        float support = gradients[i];
        if (i > 0 && i + 1 < count && !obscured(i-1) && !obscured(i+1) &&
            sources[i-1] == sources[i] && sources[i+1] == sources[i]) {
            const auto left = backgrounds[i-1], right = backgrounds[i+1];
            const auto across = MixOklab(left,right,.5f);
            support = std::max(support, ColorSupport(left,right)*ColorSupport(edge,across));
        }
        seam[i] = MixOklab(background,edge,std::lerp(ColorSupport(edge,background),1.f,support));
        accents[i] = MixOklab(background,edge,support);
    }
    unsigned accentCount = 0;
    for (int i = 0; i < count; ++i) {
        if (!obscured(i)) {
            accents[accentCount++] = accents[i];
            continue;
        }
        if (previous && previous->seam && previousSources && (*previousSources)[i] == sources[i]) {
            seam[i] = (*previous->seam)[i];
            continue;
        }
        int left = i-1, right = i+1;
        while (left >= 0 && (obscured(left) || sources[left] != sources[i])) --left;
        while (right < count && (obscured(right) || sources[right] != sources[i])) ++right;
        if (left >= 0 && right < count)
            seam[i] = MixOklab(seam[left],seam[right],float(i-left)/(right-left));
        else if (left >= 0) seam[i] = seam[left];
        else if (right < count) seam[i] = seam[right];
    }
    for (std::size_t i = 0; i < page.background.size(); ++i)
        page.background[i] = SurfaceAt(seam,(i + .5f)/page.background.size());
    if (accentCount) {
        ReadAccents(page, std::span<const Oklab>(accents.data(),accentCount));
    } else if (previous) {
        page.primary = previous->primary;
        page.secondary = previous->secondary;
    }
    return page;
}

float TintDistanceSquared(Oklab a, Oklab b) {
    a.l = b.l = 0.f;
    return ColorDistanceSquared(a,b);
}

bool Similar(const PageColors& a, const PageColors& b) {
    if (a.seam && b.seam) {
        for (std::size_t i = 0; i < a.seam->size(); ++i)
            if (ColorDistanceSquared((*a.seam)[i], (*b.seam)[i]) > .005f*.005f) return false;
    } else {
        if (a.seam.has_value() != b.seam.has_value()) return false;
        for (std::size_t i = 0; i < a.background.size(); ++i)
            if (ColorDistanceSquared(a.background[i],b.background[i]) > .020f*.020f) return false;
    }
    return TintDistanceSquared(a.primary,b.primary) <= .035f*.035f &&
           TintDistanceSquared(a.secondary,b.secondary) <= .045f*.045f;
}

bool IsDesktop(HWND window, std::wstring_view type) {
    return !window || window == GetShellWindow() || window == GetDesktopWindow() ||
           type == L"Progman" || type == L"WorkerW";
}

bool ShellPopupUnderPointer(const SceneLayout& layout, HWND foreground, HWND taskbar) {
    POINT cursor{};
    if (!GetCursorPos(&cursor) || cursor.x < layout.screenX || cursor.x >= layout.screenX + layout.pixelWidth ||
        cursor.y < layout.screenY - 4*layout.pixelHeight) return false;
    auto window = GetAncestor(WindowFromPoint(cursor), GA_ROOT);
    if (window == taskbar && cursor.y >= layout.screenY) {
        window = GetAncestor(WindowFromPoint({cursor.x,layout.screenY-layout.pixelHeight}),GA_ROOT);
    }
    if (!window || !taskbar || window == foreground || window == taskbar) return false;
    wchar_t type[40]{};
    GetClassNameW(window,type,ARRAYSIZE(type));
    if (IsDesktop(window,type)) return false;
    DWORD owner{}, shell{};
    GetWindowThreadProcessId(window, &owner);
    GetWindowThreadProcessId(taskbar, &shell);
    return owner && owner == shell && (GetWindowLongPtrW(window,GWL_STYLE) & WS_POPUP);
}

bool AuxiliarySurface(LONG_PTR style, LONG_PTR extended, HWND owner, bool foreground) {
    return !foreground && !(extended & WS_EX_APPWINDOW) && (extended & WS_EX_NOACTIVATE) &&
           ((extended & WS_EX_TOOLWINDOW) || (owner && (style & WS_POPUP)));
}

struct VisibleSurface {
    HWND window;
    RECT bounds;
    bool auxiliary{};
};

BOOL CALLBACK CollectSurface(HWND window, LPARAM parameter) {
    if (!IsWindowVisible(window) || IsIconic(window)) return TRUE;
    DWORD cloaked{};
    if (SUCCEEDED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked) return TRUE;
    RECT bounds{};
    if (FAILED(DwmGetWindowAttribute(window,DWMWA_EXTENDED_FRAME_BOUNDS,&bounds,sizeof(bounds))) &&
        !GetWindowRect(window,&bounds)) return TRUE;
    if (bounds.right > bounds.left && bounds.bottom > bounds.top) {
        const bool auxiliary = AuxiliarySurface(GetWindowLongPtrW(window,GWL_STYLE),
            GetWindowLongPtrW(window,GWL_EXSTYLE),GetWindow(window,GW_OWNER),window == GetForegroundWindow());
        reinterpret_cast<std::vector<VisibleSurface>*>(parameter)->push_back({window,bounds,auxiliary});
    }
    return TRUE;
}

struct SeamCapture {
    SeamSources sources{};
    std::array<bool, SeamColors{}.size()> blocked{};
    std::array<LONG, SeamColors{}.size()> top{}, edgeTop{};
};

SeamCapture CaptureRegions(RECT context, RECT seam, std::span<const VisibleSurface> windows) {
    SeamCapture result;
    constexpr int count = static_cast<int>(SeamColors{}.size());
    for (int i = 0; i < count; ++i) {
        const LONG left = seam.left + (seam.right-seam.left)*i/count;
        const LONG right = seam.left + (seam.right-seam.left)*(i+1)/count;
        const POINT anchor{left+(right-left)/2,seam.bottom-1};
        const auto source = std::find_if(windows.begin(),windows.end(),[&](const VisibleSurface& surface) {
            return !surface.auxiliary && PtInRect(&surface.bounds,anchor) != FALSE;
        });
        LONG top = context.top;
        if (source != windows.end()) {
            result.sources[i] = source->window;
            top = std::max(top,source->bounds.top);
        }
        // Stop below occluding windows when gathering context above the edge.
        for (auto above = windows.begin(); above != source; ++above) {
            const auto& box = above->bounds;
            if (box.left < right && box.right > left && box.top < seam.bottom && box.bottom > top) {
                if (above->auxiliary && box.bottom > seam.top) result.blocked[i] = true;
                top = std::min(seam.bottom-1,box.bottom);
            }
        }
        result.top[i] = std::min(top,seam.bottom-1);
        result.edgeTop[i] = std::max(seam.top,result.top[i]);
    }
    return result;
}

bool CaptureAdjoining(Bitmap& contextBitmap, Bitmap& edgeBitmap, HDC screen, RECT seam,
                      const SeamCapture& regions) {
    if (!contextBitmap.Resize(screen,SampleWidth,SampleHeight) ||
        !edgeBitmap.Resize(screen,SeamWidth,SeamHeight)) return false;
    SetStretchBltMode(contextBitmap.Dc(),HALFTONE);
    SetStretchBltMode(edgeBitmap.Dc(),HALFTONE);
    SetBrushOrgEx(contextBitmap.Dc(),0,0,nullptr);
    SetBrushOrgEx(edgeBitmap.Dc(),0,0,nullptr);
    std::fill(contextBitmap.Pixels().begin(),contextBitmap.Pixels().end(),0u);
    std::fill(edgeBitmap.Pixels().begin(),edgeBitmap.Pixels().end(),0u);
    constexpr int count = static_cast<int>(SeamColors{}.size());
    for (int first = 0; first < count;) {
        if (regions.blocked[first]) { ++first; continue; }
        int last = first+1;
        while (last < count && !regions.blocked[last] && regions.sources[last] == regions.sources[first] &&
               regions.top[last] == regions.top[first] && regions.edgeTop[last] == regions.edgeTop[first]) ++last;
        const LONG left = seam.left+(seam.right-seam.left)*first/count;
        const LONG right = seam.left+(seam.right-seam.left)*last/count;
        const int x = first*SampleWidth/count, endX = last*SampleWidth/count;
        const int edgeX = first*SeamWidth/count, edgeEndX = last*SeamWidth/count;
        const LONG contextBottom = std::max(regions.top[first]+1,regions.edgeTop[first]);
        if (!StretchBlt(contextBitmap.Dc(),x,0,endX-x,SampleHeight,screen,left,regions.top[first],
                        right-left,contextBottom-regions.top[first],SRCCOPY) ||
            !StretchBlt(edgeBitmap.Dc(),edgeX,0,edgeEndX-edgeX,SeamHeight,screen,left,regions.edgeTop[first],
                        right-left,seam.bottom-regions.edgeTop[first],SRCCOPY)) return false;
        first = last;
    }
    return true;
}

}

std::optional<PageColors> PagePaletteSampler::Update(const SceneLayout& layout) {
    const auto now = GetTickCount64();
    const auto foreground = GetForegroundWindow();
    if (foreground != foreground_) {
        foreground_ = foreground;
        // Let the foreground animation settle without bringing a scheduled capture forward.
        nextSample_ = std::max(nextSample_, now + 300);
    }
    if (now < nextSample_ || now < holdUntil_) return std::nullopt;
    nextSample_ = now + 550;
    const auto taskbar = reinterpret_cast<HWND>(layout.taskbarWindow);
    if (ShellPopupUnderPointer(layout, foreground, taskbar)) {
        holdUntil_ = now + 500;
        return std::nullopt;
    }
    std::vector<VisibleSurface> windows;
    if (!EnumWindows(CollectSurface,reinterpret_cast<LPARAM>(&windows))) return std::nullopt;
    const LONG bottom = layout.screenY-std::max(1,MulDiv(2,static_cast<int>(layout.dpi),96));
    const RECT seam{layout.screenX,std::max<LONG>(layout.monitorTop,bottom-MulDiv(18,static_cast<int>(layout.dpi),96)),
            layout.screenX+layout.pixelWidth,bottom};
    const RECT box{seam.left,std::max<LONG>(layout.monitorTop,bottom-
            std::max(8L*layout.pixelHeight,(bottom-layout.monitorTop)/2)),seam.right,seam.top};
    const auto regions = CaptureRegions(box,seam,windows);
    for (std::size_t i = 0; i < regions.sources.size(); ++i) {
        if (!regions.blocked[i] || (measured_ && measured_->seam && lastSources_[i] == regions.sources[i])) continue;
        bool available = false;
        for (std::size_t j = 0; j < regions.sources.size(); ++j)
            available |= !regions.blocked[j] && regions.sources[j] == regions.sources[i];
        if (!available) return std::nullopt;
    }
    const auto screen = GetDC(nullptr);
    if (!screen) return std::nullopt;
    const bool captured = CaptureAdjoining(sample_,seamSample_,screen,seam,regions);
    if (captured) GdiFlush();
    ReleaseDC(nullptr, screen);
    if (!captured || foreground != GetForegroundWindow()) return std::nullopt;

    const auto pixels = sample_.Pixels();
    const bool sameSources = regions.sources == lastSources_ && regions.blocked == lastBlocked_;
    const bool samePage = measured_ && sameSources && std::ranges::equal(lastPixels_, pixels);
    const auto seamPixels = seamSample_.Pixels();
    const bool sameSeam = measured_ && std::ranges::equal(lastSeamPixels_, seamPixels);
    const bool unchanged = samePage && sameSeam;
    if (!unchanged) {
        measured_ = ReadTaskbarColors(pixels, seamPixels, regions.sources, regions.blocked,
                                      measured_ ? &*measured_ : nullptr, &lastSources_);
        if (!samePage) lastPixels_.assign(pixels.begin(), pixels.end());
        if (!sameSeam) lastSeamPixels_.assign(seamPixels.begin(), seamPixels.end());
        lastSources_ = regions.sources;
        lastBlocked_ = regions.blocked;
    }
    auto colors = *measured_;
    if (accepted_) {
        const float straight = TintDistanceSquared(colors.primary,accepted_->primary) +
                               TintDistanceSquared(colors.secondary,accepted_->secondary);
        const float swapped = TintDistanceSquared(colors.primary,accepted_->secondary) +
                              TintDistanceSquared(colors.secondary,accepted_->primary);
        if (swapped < straight) std::swap(colors.primary,colors.secondary);
    }
    if (accepted_ && Similar(colors, *accepted_)) {
        if (unchanged) nextSample_ = now + 1'100;
        return std::nullopt;
    }
    accepted_ = colors;
    return accepted_;
}

}
