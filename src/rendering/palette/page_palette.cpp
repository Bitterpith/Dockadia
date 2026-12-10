#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "page_palette.hpp"
#include "taskbar_surface.hpp"

#include <dwmapi.h>

namespace dockadia {
namespace {

// Sample the visible page in physical screen coordinates. Each depth step is
// about 3 DIPs. Keep separate taps so a resize does not blend text into the page.
constexpr int ColumnCount = PageSampleColumns, Taps = 5, DepthRows = 32;
constexpr float DepthDecay = .86f;
constexpr int SampleWidth = ColumnCount*Taps;

struct ColorCluster {
    Oklab sum{};
    float weight{};

    void Add(Oklab color, float amount) {
        sum.l += color.l*amount;
        sum.a += color.a*amount;
        sum.b += color.b*amount;
        weight += amount;
    }

    Oklab Mean() const { return {sum.l/weight, sum.a/weight, sum.b/weight}; }
};

struct ColumnColor {
    Oklab color{};
    float coverage{};
    float darkening{};
};

using Columns = std::array<ColumnColor, ColumnCount>;
using ColumnWeights = std::array<float, ColumnCount>;
using Mask = std::array<bool,ColumnCount>;

ColumnColor ReadRow(const std::uint32_t* pixels) {
    std::array<Oklab,Taps> colors;
    std::transform(pixels,pixels+Taps,colors.begin(),ToOklab);
    ColorCluster best;
    for (const auto seed : colors) {
        ColorCluster group;
        for (const auto color : colors) {
            if (ColorDistanceSquared(color,seed) <= .026f*.026f) group.Add(color,1.f);
        }
        if (group.weight > best.weight) best = group;
    }
    return {best.Mean(),best.weight/Taps};
}

ColumnColor ReadColumn(std::span<const std::uint32_t> pixels, int x) {
    std::array<ColumnColor,DepthRows> rows;
    std::array<float,DepthRows> votes;
    float depthWeight = 1.f, available = 0.f;
    for (int d = 0; d < DepthRows; ++d) {
        rows[d] = ReadRow(pixels.data()+(DepthRows-1-d)*SampleWidth+x*Taps);
        votes[d] = depthWeight*rows[d].coverage;
        available += depthWeight;
        depthWeight *= DepthDecay;
    }

    // A surface needs some depth to outvote a thin rule or scrollbar. Beyond
    // that point a large window higher up cannot take over the adjoining band.
    float bestScore = 0.f;
    Oklab seed{};
    for (const auto& row : rows) {
        float score = 0.f;
        for (int d = 0; d < DepthRows; ++d)
            if (ColorDistanceSquared(row.color,rows[d].color) <= .034f*.034f) score += votes[d];
        if (score > bestScore) {
            bestScore = score;
            seed = row.color;
        }
    }

    ColorCluster edge;
    float proximity = 1.f;
    for (int d = 0; d < DepthRows; ++d) {
        if (ColorDistanceSquared(seed,rows[d].color) <= .034f*.034f)
            edge.Add(rows[d].color,proximity*votes[d]);
        proximity *= .55f;
    }
    const auto color = edge.Mean();
    // Measure smooth darkening towards an upper edge. A sharp border or a
    // different hue supplies no estimate of a shadow on this surface.
    std::array<float,5> darkening{};
    for (int d = 4; d <= 8; ++d) {
        const auto upper = rows[d].color, half = rows[d/2].color;
        const float loss = rows[0].color.l-upper.l;
        const Oklab chromaShift{0.f,color.a-upper.a,color.b-upper.b};
        if (loss > 0.f && loss < .15f && ColorDistanceSquared(color,rows[0].color) < .025f*.025f &&
            ColorDistanceSquared(chromaShift,{}) < .014f*.014f &&
            half.l < rows[0].color.l-.16f*loss && half.l > upper.l+.16f*loss)
            darkening[d-4] = loss*6.f/d;
    }
    std::ranges::sort(darkening);
    return {color,bestScore/available,darkening[2]};
}

void CorrectShadows(Columns& columns) {
    constexpr float noise = .003f;
    for (int first = 0; first < ColumnCount;) {
        if (columns[first].darkening < noise) { ++first; continue; }
        int end = first+1;
        while (end < ColumnCount && columns[end].darkening >= noise &&
               ColorDistanceSquared(columns[end-1].color,columns[end].color) < .06f*.06f) ++end;
        float covariance = 0.f, variance = 0.f;
        const auto observe = [&](int outside, int edge, int step) {
            if (outside < 0 || outside >= ColumnCount || columns[outside].darkening >= noise ||
                columns[outside].coverage < .50f) return;
            const auto clear = columns[outside].color;
            // Continue the exposed lateral slope before measuring the drop.
            // Otherwise a real light-to-dark gradient biases the shadow estimate.
            int outerColumn = outside;
            for (int k = 0; k < 2; ++k) {
                const int next = outerColumn-step;
                if (next < 0 || next >= ColumnCount || columns[next].darkening >= noise ||
                    columns[next].coverage < .50f || ColorDistanceSquared(columns[next].color,columns[outerColumn].color) > .025f*.025f) break;
                outerColumn = next;
            }
            for (int k = 0; k < std::min(6,end-first); ++k) {
                const int x = edge+step*k;
                const auto& shaded = columns[x];
                const float distance = outerColumn == outside ? 0.f : static_cast<float>(x-outerColumn)/(outside-outerColumn);
                const auto expected = outerColumn == outside ? clear : MixOklab(columns[outerColumn].color,clear,distance);
                const Oklab hue{0.f,expected.a-shaded.color.a,expected.b-shaded.color.b};
                const float lift = expected.l-shaded.color.l;
                if (ColorDistanceSquared(hue,{}) > .012f*.012f || std::abs(lift) > shaded.darkening+.012f) break;
                covariance += shaded.darkening*lift;
                variance += shaded.darkening*shaded.darkening;
            }
        };
        observe(first-1,first,1);
        observe(end,end-1,-1);
        if (variance >= .012f*.012f) {
            // Only remove the lightness loss corroborated by an exposed side.
            const float scale = std::clamp(covariance/variance,0.f,1.4f);
            for (int i = first; i < end; ++i)
                columns[i].color.l = std::min(1.f,columns[i].color.l+std::min(.06f,scale*columns[i].darkening));
        }
        first = end;
    }
}

struct EdgeObservation {
    Oklab color{};
    float support{};
};

float ColorAffinity(Oklab a, Oklab b) {
    constexpr float tolerance = .042f;
    return 1.f/(1.f+ColorDistanceSquared(a,b)/(tolerance*tolerance));
}

EdgeObservation ObserveEdge(std::span<const std::uint32_t> band, int x) {
    std::array<Oklab,DepthRows> profile;
    for (int d = 0; d < DepthRows; ++d)
        profile[d] = ToOklab(band[(DepthRows-1-d)*SampleWidth+x]);

    // Nominate a colour close to the bar. Nearby samples let a fine border
    // or a glyph interrupt the very first row without defining the surface.
    EdgeObservation best;
    for (int depth : {0,1,3}) {
        const auto color = profile[depth];
        float nearSupport = 0.f, farSupport = 0.f;
        for (int d = 0; d < DepthRows/2; ++d) {
            nearSupport += ColorAffinity(color,profile[d]);
            farSupport += ColorAffinity(color,profile[d+DepthRows/2]);
        }
        // The harmonic mean gives partial credit for a textured or partly
        // covered surface, but a solid patch in just one half is weak evidence.
        const float support = 2.f*nearSupport*farSupport/(nearSupport+farSupport);
        if (support > best.support) best = {color,support};
    }
    return best;
}

Oklab AdjacentSurfaceColor(std::span<const std::uint32_t> band) {
    std::array<EdgeObservation,SampleWidth> taps;
    for (int x = 0; x < SampleWidth; ++x) taps[x] = ObserveEdge(band,x);

    float bestScore = -1.f;
    ColorCluster best;
    for (const auto& seed : taps) {
        ColorCluster cluster;
        float firstMoment = 0.f, separation = 0.f;
        for (int x = 0; x < SampleWidth; ++x) {
            const auto& tap = taps[x];
            const float affinity = ColorAffinity(seed.color,tap.color);
            const float weight = affinity*affinity*tap.support;
            // Sum the distance to each earlier matching tap in one pass.
            separation += weight*(x*cluster.weight-firstMoment);
            firstMoment += x*weight;
            cluster.Add(tap.color,weight);
        }
        // Total evidence times its mean pairwise distance (up to a constant).
        const float score = separation/cluster.weight;
        if (score > bestScore) {
            bestScore = score;
            best = cluster;
        }
    }
    return best.Mean();
}

using Runs = std::array<int,ColumnCount>;

Runs ContinuousRuns(const Columns& columns) {
    Runs runs{};
    ColumnWeights delta{};
    for (int x = 1; x < ColumnCount; ++x)
        delta[x] = std::sqrt(ColorDistanceSquared(columns[x].color,columns[x-1].color));
    for (int x = 1; x < ColumnCount; ++x) {
        std::array<float,6> around{};
        int count = 0;
        for (int k = std::max(1,x-3); k <= std::min(ColumnCount-1,x+3); ++k)
            if (k != x) around[count++] = delta[k];
        std::sort(around.begin(),around.begin()+count);
        const float typical = around[(count-1)/2];
        runs[x] = runs[x-1] + (delta[x] > std::max(.009f,3.5f*typical));
    }
    return runs;
}

struct Span {
    int first{}, last{};
    float weight{};
};

Oklab Slope(const Columns& columns, int from, int to) {
    const auto a = columns[from].color, b = columns[to].color;
    const float width = static_cast<float>(std::max(1,to-from));
    return {(b.l-a.l)/width,(b.a-a.a)/width,(b.b-a.b)/width};
}

bool CanJoin(const Columns& columns, Span left, Span right) {
    const int a = left.last, b = right.first;
    const auto direction = Slope(columns,a,b);
    const float speed = std::sqrt(ColorDistanceSquared(direction,{}));
    if (speed == 0.f) return true;
    const auto along = [&](Oklab slope) {
        return (slope.l*direction.l+slope.a*direction.a+slope.b*direction.b)/speed;
    };
    const float approach = along(Slope(columns,std::max(left.first,a-5),a));
    const float exit = along(Slope(columns,b,std::min(right.last,b+5)));
    // Across a hole, allow the colour to advance at a rate actually seen on
    // either bank. An abrupt change between neighbours has almost no distance.
    return speed <= .007f/(b-a) + .0012f + 2.f*std::max({0.f,approach,exit});
}

struct Surface {
    Mask support{};
    bool gradient{};
};

Surface FindSurface(const Columns& columns, const Runs& runs, const ColumnWeights& foreground) {
    std::array<Span,ColumnCount> spans{};
    int count = 0;
    for (int x = 0; x < ColumnCount;) {
        if (columns[x].coverage < .30f) { ++x; continue; }
        Span span{x,x,columns[x].coverage};
        while (++x < ColumnCount && runs[x] == runs[span.first] && columns[x].coverage >= .30f) {
            span.last = x;
            span.weight += columns[x].coverage;
        }
        if (span.last > span.first) spans[count++] = span;
    }
    Surface fallback;
    fallback.support.fill(true);
    if (!count) return fallback;

    // Matching flanks support the gap between them, up to twice the narrower
    // flank's own evidence. The gap itself never supplies a colour.
    std::array<float,ColumnCount> scores{};
    std::array<int,ColumnCount> previous{};
    int best = 0;
    for (int i = 0; i < count; ++i) {
        previous[i] = -1;
        for (int j = 0; j < i; ++j) {
            const float gap = static_cast<float>(spans[i].first-spans[j].last-1);
            const float bridge = std::min(gap,2.f*std::min(spans[j].weight,spans[i].weight));
            if (scores[j]+bridge > scores[i] && CanJoin(columns,spans[j],spans[i])) {
                scores[i] = scores[j]+bridge;
                previous[i] = j;
            }
        }
        scores[i] += spans[i].weight;
        for (int x = spans[i].first; x <= spans[i].last; ++x)
            scores[i] += .75f/ColumnCount*foreground[x]*columns[x].coverage;
        if (scores[i] > scores[best]) best = i;
    }

    if (scores[best] < ColumnCount*.40f) return fallback;
    Mask mask{};
    int changing = 0, comparable = 0;
    constexpr int stride = 6;
    for (int i = best; i >= 0; i = previous[i]) {
        const auto span = spans[i];
        for (int x = span.first; x <= span.last; ++x) {
            mask[x] = true;
            if (x < span.first+stride) continue;
            ++comparable;
            const auto a = columns[x-stride].color, m = columns[x-stride/2].color, b = columns[x].color;
            const float delta = std::sqrt(ColorDistanceSquared(a,b));
            if (delta <= .0014f || ColorDistanceSquared(m,MixOklab(a,b,.5f)) > .27f*delta*delta+.0008f*.0008f) continue;
            ++changing;
        }
    }
    // Require progression within observed spans and across a substantial share
    // of the available width. A few feathered boundaries cannot create a ramp.
    if (changing < ColumnCount/8 || 3*changing < comparable) return {mask,false};
    float spread = 0.f;
    for (int i = 0; i < ColumnCount; ++i) {
        if (!mask[i]) continue;
        for (int j = 0; j < i; ++j)
            if (mask[j]) spread = std::max(spread,ColorDistanceSquared(columns[i].color,columns[j].color));
    }
    return {mask,spread >= .012f*.012f};
}

Oklab Reconstruct(const Columns& columns, const Runs& runs, const Mask& support, float x) {
    int left = std::min(ColumnCount-1,static_cast<int>(std::floor(x)));
    int right = std::max(0,static_cast<int>(std::ceil(x)));
    while (left >= 0 && !support[left]) --left;
    while (right < ColumnCount && !support[right]) ++right;
    if (left < 0) left = right;
    if (right == ColumnCount) right = left;
    const auto anchor = [&](int i) {
        ColorCluster local;
        for (int j = std::max(0,i-1); j <= std::min(ColumnCount-1,i+1); ++j)
            if (support[j] && runs[j] == runs[i]) local.Add(columns[j].color,columns[j].coverage*(i==j ? 2.f : 1.f));
        return local.Mean();
    };
    if (left == right) return anchor(left);
    return MixOklab(anchor(left),anchor(right),(x-left)/(right-left));
}

using EdgeWitnesses = std::array<bool,SampleWidth>;
constexpr int MinEdgePairs = (SampleWidth/32)*(SampleWidth/32);
constexpr float EdgeColorToleranceSquared = .012f*.012f;

struct BandColor {
    std::span<const std::uint32_t> band;
    std::uint32_t pixel;
    Oklab color = ToOklab(pixel);

    bool Matches(std::uint32_t sample) const {
        return (sample & 0xffffffu) == (pixel & 0xffffffu) ||
               ColorDistanceSquared(ToOklab(sample),color) <= EdgeColorToleranceSquared;
    }

    std::uint32_t PixelAt(int x, int depth) const { return band[(DepthRows-1-depth)*SampleWidth+x]; }
    bool MatchesAt(int x, int depth) const { return Matches(PixelAt(x,depth)); }

    bool ExtendsIntoPage(int x) const {
        // Check near, middle and deep rows. A second row in each range lets a
        // text stroke cross an otherwise exposed strip of background.
        return (MatchesAt(x,1) || MatchesAt(x,3)) && (MatchesAt(x,6) || MatchesAt(x,12)) &&
               (MatchesAt(x,20) || MatchesAt(x,30));
    }
};

int DistantPairs(const EdgeWitnesses& left, const EdgeWitnesses& right) {
    constexpr int separation = SampleWidth/2;
    int eligible = 0, pairs = 0;
    for (int x = separation; x < SampleWidth; ++x) {
        eligible += left[x-separation];
        if (right[x]) pairs += eligible;
    }
    return pairs;
}

int ExclusivePairs(EdgeWitnesses witnesses, const EdgeWitnesses& other) {
    for (int x = 0; x < SampleWidth; ++x) witnesses[x] = witnesses[x] && !other[x];
    return DistantPairs(witnesses,witnesses);
}

// The edge nominates colours. A colour gets independent support when it also
// extends into the page at horizontally distant positions in the same capture.
std::optional<Oklab> SharedEdgeColor(std::span<const std::uint32_t> band,
                                     std::span<const std::uint32_t> edge, const std::optional<SeamColors>& seam) {
    struct Tap {
        Oklab color;
        bool backed;
    };
    std::array<Tap,SampleWidth> taps;
    for (int x = 0; x < SampleWidth; ++x) {
        const BandColor sample{band,edge[x]};
        taps[x] = {sample.color,sample.ExtendsIntoPage(x)};
    }

    // A smooth model has its own witnesses. Matching the two ends of a curved
    // gradient is insufficient to replace the equally well-supported curve.
    EdgeWitnesses gradientWitnesses{};
    if (seam) {
        for (int x = 0; x < SampleWidth; ++x) {
            const auto predicted = SurfaceAt(*seam,(x+.5f)/SampleWidth);
            gradientWitnesses[x] = taps[x].backed &&
                                   ColorDistanceSquared(taps[x].color,predicted) <= .020f*.020f;
        }
    }
    std::array<bool,SampleWidth> tried{};
    std::optional<Oklab> best;
    float bestScore = 0.f;
    for (int i = 0; i < SampleWidth; ++i) {
        if (!taps[i].backed || tried[i]) continue;
        const auto seed = taps[i].color;
        EdgeWitnesses witnesses{};
        ColorCluster edgeColor;
        int contact = 0;
        for (int x = 0; x < SampleWidth; ++x) {
            const float difference = ColorDistanceSquared(taps[x].color,seed);
            if (difference <= .003f*.003f) tried[x] = true;
            if (difference > EdgeColorToleranceSquared) continue;
            ++contact;
            if (!taps[x].backed) continue;
            witnesses[x] = true;
            edgeColor.Add(taps[x].color,1.f);
        }

        // Count corroborating pairs, not the area of a single flat patch.
        // One or two isolated strokes at the opposite edge carry little weight.
        const int pairs = DistantPairs(witnesses,witnesses);
        if (contact < SampleWidth/8 || pairs < MinEdgePairs) continue;
        // Evidence consistent with both models says nothing about which to use.
        // The replacement must win at distant taps where the models disagree.
        if (seam && ExclusivePairs(witnesses,gradientWitnesses) <= ExclusivePairs(gradientWitnesses,witnesses)) continue;
        // Each gap contributes its width, supported by matching taps on both
        // sides. This distinguishes the surrounding page from one wide card.
        int left = 0;
        float spanSupport = static_cast<float>(pairs);
        for (const bool present : witnesses) {
            if (present) ++left;
            else spanSupport += left*(edgeColor.weight-left);
        }
        const float score = spanSupport*contact;
        if (score > bestScore) {
            best = edgeColor.Mean();
            bestScore = score;
        }
    }
    return best;
}

void DiscardNarrowRuns(EdgeWitnesses& witnesses) {
    auto end = witnesses.begin();
    while (end != witnesses.end()) {
        const auto first = std::find(end,witnesses.end(),true);
        end = std::find(first,witnesses.end(),false);
        if (end-first < Taps) std::fill(first,end,false);
    }
}

PageColors GradientPage(const SeamColors& seam) {
    PageColors page;
    page.seam = seam;
    for (std::size_t i = 0; i < page.background.size(); ++i)
        page.background[i] = SurfaceAt(seam,(static_cast<float>(i)+.5f)/page.background.size());
    return page;
}

// A shallow toolbar need not reach the deep probes. Fit its edge across the
// entire bar, then verify the fit against two separate rows inside the page.
std::optional<PageColors> ShallowEdgeSurface(std::span<const std::uint32_t> band,
                                            std::span<const std::uint32_t> edge,
                                            const std::optional<SeamColors>& existing) {
    std::array<Oklab,SampleWidth> colors;
    std::transform(edge.begin(),edge.end(),colors.begin(),ToOklab);
    SeamColors anchors;
    constexpr int width = SampleWidth/static_cast<int>(SeamColors{}.size());
    static_assert(width*SeamColors{}.size() == SampleWidth);
    for (std::size_t i = 0; i < anchors.size(); ++i) {
        const auto region = std::span(colors).subspan(i*width,width);
        float bestScore = -1.f;
        for (const auto sample : region) {
            float score = 0.f;
            for (const auto color : region) score += ColorAffinity(sample,color);
            if (score > bestScore) {
                bestScore = score;
                anchors[i] = sample;
            }
        }
    }

    ColorCluster verified;
    int agreesWithExisting = 0;
    for (int col = 0; col < ColumnCount; ++col) {
        const float before = verified.weight;
        for (int x = col*Taps; x < (col+1)*Taps; ++x) {
            const auto expected = SurfaceAt(anchors,(x+.5f)/SampleWidth);
            if (ColorDistanceSquared(colors[x],expected) > EdgeColorToleranceSquared) continue;
            const BandColor tap{band,edge[x]};
            if (!tap.MatchesAt(x,0) || !tap.MatchesAt(x,1)) continue;
            verified.Add(colors[x],1.f);
            if (existing && ColorDistanceSquared(colors[x],SurfaceAt(*existing,(x+.5f)/SampleWidth)) <= EdgeColorToleranceSquared)
                ++agreesWithExisting;
        }
        if (verified.weight == before) return std::nullopt;
    }
    if (verified.weight <= SampleWidth/2) return std::nullopt;
    // Preserve a deeper gradient that already accounts for most of this strip.
    if (existing && 2*agreesWithExisting >= verified.weight) return std::nullopt;

    PageColors result;
    const auto mean = verified.Mean();
    if (std::ranges::all_of(anchors,[&](Oklab color) {
            return ColorDistanceSquared(color,mean) <= EdgeColorToleranceSquared;
        })) {
        result.background.fill(mean);
    } else {
        return GradientPage(anchors);
    }
    return result;
}

Oklab FallbackColor(std::span<const std::uint32_t> band, std::span<const std::uint32_t> edge) {
    // Every continuous strip wider than half the taskbar contains its midpoint.
    const int middle = SampleWidth/2;
    const BandColor candidate{band,edge[middle]};
    const auto touchesBar = [&](int x) { return candidate.Matches(edge[x]) && candidate.MatchesAt(x,0); };
    int first = middle, end = middle;
    while (first > 0 && touchesBar(first-1)) --first;
    while (end < SampleWidth && touchesBar(end)) ++end;
    if (end-first <= SampleWidth/2) return AdjacentSurfaceColor(band);

    // One patch must reach the bar. The other may be visible only above a
    // shallow obstruction. Require a full sampling column at three depths.
    constexpr int upperRow = 12;
    EdgeWitnesses exposed{}, aboveCover{};
    for (int x = 0; x < SampleWidth; ++x) {
        if (!candidate.MatchesAt(x,upperRow) || !candidate.MatchesAt(x,20) || !candidate.MatchesAt(x,30)) continue;
        exposed[x] = x >= first && x < end && (candidate.MatchesAt(x,1) || candidate.MatchesAt(x,3));
        aboveCover[x] = !candidate.Matches(edge[x]);
    }
    DiscardNarrowRuns(exposed);
    DiscardNarrowRuns(aboveCover);
    if (DistantPairs(exposed,aboveCover) + DistantPairs(aboveCover,exposed) < MinEdgePairs) return AdjacentSurfaceColor(band);

    // Keep the normal edge samples wherever visible. For an obscured margin,
    // use the first verified upper row, with the same weight as an exposed tap.
    ColorCluster background;
    for (int x = 0; x < SampleWidth; ++x) {
        if (candidate.Matches(edge[x]) && candidate.ExtendsIntoPage(x)) background.Add(ToOklab(edge[x]),1.f);
        else if (aboveCover[x]) background.Add(ToOklab(candidate.PixelAt(x,upperRow)),1.f);
    }
    return background.Mean();
}

PageColors ReadTaskbarColors(std::span<const std::uint32_t> capture, const ColumnWeights& foreground) {
    const auto pixels = capture.first(SampleWidth*DepthRows);
    Columns columns;
    for (int x = 0; x < ColumnCount; ++x) columns[x] = ReadColumn(pixels,x);
    CorrectShadows(columns);
    const auto runs = ContinuousRuns(columns);
    PageColors page;
    const auto surface = FindSurface(columns,runs,foreground);
    if (surface.gradient) {
        SeamColors seam;
        for (std::size_t i = 0; i < seam.size(); ++i)
            seam[i] = Reconstruct(columns,runs,surface.support,(static_cast<float>(i)+.5f)*ColumnCount/seam.size()-.5f);
        page = GradientPage(seam);
    }
    const auto edge = capture.last(SampleWidth);
    if (const auto strip = ShallowEdgeSurface(pixels,edge,page.seam)) return *strip;
    auto shared = SharedEdgeColor(pixels,edge,page.seam);
    const auto nextRow = pixels.last(SampleWidth);
    if (!shared && !std::ranges::equal(edge,nextRow)) shared = SharedEdgeColor(pixels,nextRow,page.seam);
    if (shared) {
        page.seam.reset();
        page.background.fill(*shared);
    } else if (!page.seam) {
        page.background.fill(FallbackColor(pixels,edge));
    }
    return page;
}

RECT SamplingBand(const SceneLayout& layout, int innerInset, int outerInset) {
    const auto dpi = static_cast<int>(layout.dpi);
    const auto bottom = std::max(layout.monitorTop+1,layout.screenY-MulDiv(innerInset,dpi,96));
    const auto top = std::clamp(layout.screenY-MulDiv(outerInset,dpi,96),layout.monitorTop,bottom-1);
    return {layout.screenX,top,layout.screenX+layout.pixelWidth,bottom};
}

bool CaptureBand(Bitmap& image, HDC screen, RECT area, LONG edgeY) {
    if (!image.Resize(screen,SampleWidth,DepthRows+1)) return false;
    SetStretchBltMode(image.Dc(),COLORONCOLOR);
    return StretchBlt(image.Dc(),0,0,SampleWidth,DepthRows,screen,
                      area.left,area.top,area.right-area.left,area.bottom-area.top,SRCCOPY) &&
           StretchBlt(image.Dc(),0,DepthRows,SampleWidth,1,screen,
                      area.left,edgeY,area.right-area.left,1,SRCCOPY);
}

bool CapturePageBand(Bitmap& sample, PageStrip& strip, HDC screen, const SceneLayout& layout, RECT area) {
    const LONG edgeY = std::max<LONG>(layout.monitorTop,layout.screenY-1);
    RECT full{area.left,area.top,area.right,edgeY+1};
    const auto source = strip.Prepare(screen,full,layout.edge);
    const LONG dy = full.top-area.top;
    RECT band{full.left,full.top,full.right,area.bottom+dy};
    return source && CaptureBand(sample,source,band,edgeY+dy);
}

ColumnWeights ForegroundCoverage(HWND foreground, RECT area, TaskbarEdge edge) {
    ColumnWeights coverage{};
    RECT window{};
    RECT visible{};
    if (!foreground || (FAILED(DwmGetWindowAttribute(foreground,DWMWA_EXTENDED_FRAME_BOUNDS,&window,sizeof(window))) &&
                        !GetWindowRect(foreground,&window))) return coverage;
    window = ToSceneRect(window,edge);
    const LONG width = area.right-area.left;
    if (!IntersectRect(&visible,&area,&window) || (visible.right-visible.left)*3 < width) return coverage;
    const float heightShare = static_cast<float>(visible.bottom-visible.top)/(area.bottom-area.top);
    for (int i = 0; i < ColumnCount; ++i) {
        const LONG left = area.left+width*i/ColumnCount, right = area.left+width*(i+1)/ColumnCount;
        const LONG overlap = std::max(0L,std::min(right,visible.right)-std::max(left,visible.left));
        coverage[i] = heightShare*overlap/std::max(1L,right-left);
    }
    return coverage;
}

constexpr ULONGLONG SampleIntervalMs = 550;
constexpr ULONGLONG PaletteConfirmationMs = 180;

bool SimilarPalettes(const PageColors& a, const PageColors& b, float tolerance) {
    constexpr auto count = SeamColors{}.size();
    for (std::size_t i = 0; i < count; ++i) {
        const auto position = (static_cast<float>(i) + .5f) / count;
        if (ColorDistanceSquared(TaskbarSurfaceAt(a, position), TaskbarSurfaceAt(b, position)) > tolerance * tolerance)
            return false;
    }
    return true;
}

}

std::optional<PageColors> PagePaletteSampler::Update(const SceneLayout& layout) {
    const auto now = GetTickCount64();
    const auto foreground = GetForegroundWindow();
    if (foreground != foreground_) {
        foreground_ = foreground;
        nextSample_ = now + 300;
        DiscardCandidate();
    }
    const auto area = SamplingBand(layout,1,97);
    const bool moved = !IsRectEmpty(&lastArea_) && (lastEdge_ != layout.edge || !EqualRect(&lastArea_,&area));
    if (candidateSince_ && (moved || *candidateSince_ < desktopSampleAfterMs ||
                            now > nextSample_ + SampleIntervalMs)) DiscardCandidate();
    if ((!moved && now < nextSample_) || now < desktopSampleAfterMs) return std::nullopt;
    lastArea_ = area;
    lastEdge_ = layout.edge;
    nextSample_ = now + SampleIntervalMs;

    bool captured = false;
    if (const auto screen = GetDC(nullptr)) {
        captured = CapturePageBand(sample_,strip_,screen,layout,area) && GdiFlush();
        ReleaseDC(nullptr,screen);
    }
    if (!captured || foreground != GetForegroundWindow()) {
        DiscardCandidate();
        return std::nullopt;
    }

    const auto pixels = sample_.Pixels();
    const auto coverage = ForegroundCoverage(foreground,area,layout.edge);
    const bool unchanged = measured_ && lastCoverage_ == coverage && std::ranges::equal(lastCapture_,pixels);
    const auto colors = unchanged ? *measured_ : ReadTaskbarColors(pixels,coverage);
    const bool checkingCandidate = candidateSince_.has_value();
    const bool confirmed = checkingCandidate && SimilarPalettes(*measured_, colors, .024f);
    if (!unchanged) {
        lastCapture_.assign(pixels.begin(),pixels.end());
        lastCoverage_ = coverage;
        measured_ = colors;
    }

    if (accepted_ && SimilarPalettes(*accepted_, colors, .008f)) {
        DiscardCandidate();
        if (unchanged) nextSample_ = now + 2 * SampleIntervalMs;
        return std::nullopt;
    }
    if (confirmed) {
        DiscardCandidate();
        accepted_ = colors;
        return accepted_;
    }

    // Recheck a new change promptly. If the measurements keep disagreeing,
    // use the normal sampling interval until the colour settles.
    if (!checkingCandidate) nextSample_ = now + PaletteConfirmationMs;
    candidateSince_ = now;
    return std::nullopt;
}

}
