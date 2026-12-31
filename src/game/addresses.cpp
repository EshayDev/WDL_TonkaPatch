#include "game/addresses.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <emmintrin.h>
#include <vector>

namespace {
    struct Pattern {
        struct Literal {
            size_t index;
            BYTE   value;
        };
        std::vector<Literal> literals;
        size_t               length {};

        bool parse(std::string_view bytes) {
            while (!bytes.empty()) {
                const auto end   = bytes.find(' ');
                const auto token = bytes.substr(0, end);
                if (token != "?") {
                    BYTE value {};
                    auto last   = token.data() + token.size();
                    auto result = std::from_chars(token.data(), last, value, 16);
                    if (token.size() != 2 || result.ec != std::errc {} || result.ptr != last)
                        return false;
                    literals.push_back({length, value});
                }
                ++length;
                if (end == bytes.npos)
                    break;
                bytes.remove_prefix(end + 1);
            }
            return literals.size() >= 2;
        }

        bool matches(const BYTE *p) const {
            for (auto [index, value] : literals)
                if (p[index] != value)
                    return false;
            return true;
        }

        // Filter 16 possible starts at once. The final load stays within the readable span.
        bool scan(BYTE *begin, BYTE *end, BYTE *&hit) const {
            if (static_cast<size_t>(end - begin) < length)
                return true;
            auto      *limit  = end - length + 1;
            const auto filter = [](const BYTE *p, Literal byte) {
                auto data = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p + byte.index));
                return _mm_cmpeq_epi8(data, _mm_set1_epi8(static_cast<char>(byte.value)));
            };
            const auto accept = [&](BYTE *p) {
                if (!matches(p))
                    return true;
                if (hit)
                    return false;
                hit = p;
                return true;
            };
            while (limit - begin >= 16) {
                const auto mask =
                    _mm_and_si128(filter(begin, literals.front()), filter(begin, literals.back()));
                auto bits = static_cast<unsigned>(_mm_movemask_epi8(mask));
                for (; bits; bits &= bits - 1)
                    if (!accept(begin + std::countr_zero(bits)))
                        return false;
                begin += 16;
            }
            for (; begin < limit; ++begin)
                if (!accept(begin))
                    return false;
            return true;
        }
    };
} // namespace

BYTE *game::find(HMODULE renderer, Site site) {
    Pattern pattern;
    if (!renderer || !pattern.parse(site.bytes) || site.offset >= pattern.length)
        return nullptr;
    auto *base = reinterpret_cast<BYTE *>(renderer);
    auto *dos  = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    auto *nt   = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
    // The main code section has different names across storefronts. Locate it
    // by BaseOfCode so we don't page in hundreds of MB of unrelated sections.
    auto *section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        const auto start = section->VirtualAddress;
        const auto size  = section->Misc.VirtualSize;
        if (start != nt->OptionalHeader.BaseOfCode ||
            !(section->Characteristics & IMAGE_SCN_MEM_EXECUTE))
            continue;
        if (start >= nt->OptionalHeader.SizeOfImage ||
            size > nt->OptionalHeader.SizeOfImage - start)
            return nullptr;
        BYTE *hit   = nullptr;
        auto *begin = base + start;
        auto *end   = begin + size;
        for (auto *p = begin; p < end;) {
            MEMORY_BASIC_INFORMATION region {};
            if (!VirtualQuery(p, &region, sizeof region))
                return nullptr;
            auto *next =
                (std::min)(end, static_cast<BYTE *>(region.BaseAddress) + region.RegionSize);
            constexpr DWORD readableCode = PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                                           PAGE_EXECUTE_WRITECOPY;
            if (region.State != MEM_COMMIT || !(region.Protect & readableCode) ||
                (region.Protect & PAGE_GUARD)) {
                if (!pattern.scan(begin, p, hit))
                    return nullptr;
                begin = next;
            }
            p = next;
        }
        return pattern.scan(begin, end, hit) && hit ? hit + site.offset : nullptr;
    }
    return nullptr;
}
