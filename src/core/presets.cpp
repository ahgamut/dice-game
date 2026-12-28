#include "dice/core/presets.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "dice/core/levels.h"

namespace dice {

namespace {

int64_t roundHalfUp(double x) { return static_cast<int64_t>(std::floor(x + 0.5)); }

double faceAverage(const std::vector<int64_t>& faces) {
    double sum = 0;
    for (int64_t f : faces) sum += static_cast<double>(f);
    return sum / static_cast<double>(faces.size());
}

} // namespace

const char* presetName(Preset preset) {
    switch (preset) {
    case Preset::None: return "none";
    case Preset::PickedMin: return "picked-min";
    case Preset::PickedMax: return "picked-max";
    case Preset::PickedMean: return "picked-mean";
    case Preset::UnpickedMin: return "unpicked-min";
    case Preset::UnpickedMax: return "unpicked-max";
    case Preset::UnpickedMean: return "unpicked-mean";
    case Preset::Concentrate: return "concentrate";
    case Preset::Average: return "average";
    case Preset::Hot: return "hot";
    case Preset::Cold: return "cold";
    case Preset::Jackpot: return "jackpot";
    case Preset::Constant: return "constant";
    }
    return "?";
}

std::vector<std::vector<int64_t>> applyPresets(const std::vector<SettledDie>& dice, std::vector<Rng>& rngs) {
    if (rngs.size() != dice.size()) throw std::invalid_argument("applyPresets: one Rng per die");
    std::vector<int64_t> settled;
    for (const SettledDie& d : dice) settled.push_back(d.faces[static_cast<std::size_t>(d.topFace)]);

    std::vector<std::vector<int64_t>> out;
    for (std::size_t i = 0; i < dice.size(); ++i) {
        const SettledDie& d = dice[i];
        std::vector<int64_t> faces = d.faces;
        int64_t& top = faces[static_cast<std::size_t>(d.topFace)];
        Rng& rng = rngs[i];

        // The other dice's settled values.
        int64_t lo = 0, hi = 0;
        double sum = 0;
        bool any = false;
        for (std::size_t j = 0; j < dice.size(); ++j) {
            if (j == i) continue;
            lo = any ? std::min(lo, settled[j]) : settled[j];
            hi = any ? std::max(hi, settled[j]) : settled[j];
            sum += static_cast<double>(settled[j]);
            any = true;
        }
        const int64_t mean = any ? roundHalfUp(sum / static_cast<double>(dice.size() - 1)) : top;
        const auto acts = [&] {
            // hot, cold and jackpot: a chance, likelier if not picked.
            const double u = rng.uniform01();
            return u < (d.picked ? kActPicked : kActUnpicked);
        };

        switch (d.preset) {
        case Preset::None: break;
        case Preset::PickedMin: if (d.picked && any) top = lo; break;
        case Preset::PickedMax: if (d.picked && any) top = hi; break;
        case Preset::PickedMean: if (d.picked && any) top = mean; break;
        case Preset::UnpickedMin: if (!d.picked && any) top = lo; break;
        case Preset::UnpickedMax: if (!d.picked && any) top = hi; break;
        case Preset::UnpickedMean: if (!d.picked && any) top = mean; break;
        case Preset::Concentrate:
            if (d.picked) {
                const double avg = faceAverage(d.faces);
                const double n = static_cast<double>(d.faces.size());
                for (std::size_t f = 0; f < faces.size(); ++f)
                    faces[f] = f == static_cast<std::size_t>(d.topFace)
                                   ? roundHalfUp(static_cast<double>(d.faces[f]) + avg)
                                   : roundHalfUp(static_cast<double>(d.faces[f]) - avg / n);
            }
            break;
        case Preset::Average:
            if (d.picked) std::fill(faces.begin(), faces.end(), roundHalfUp(faceAverage(d.faces)));
            break;
        case Preset::Hot: if (acts()) top = 2 * top; break;
        case Preset::Cold: if (acts()) top = static_cast<int64_t>(std::floor(static_cast<double>(top) / 2)); break;
        case Preset::Jackpot:
            if (acts()) top = 3 * *std::max_element(d.faces.begin(), d.faces.end());
            break;
        case Preset::Constant: {
            const int64_t c = sampleFaceValue(rng, d.shape, d.family);
            std::fill(faces.begin(), faces.end(), c);
            break;
        }
        }
        out.push_back(std::move(faces));
    }
    return out;
}

} // namespace dice
