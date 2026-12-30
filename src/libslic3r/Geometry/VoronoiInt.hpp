#pragma once

#include <boost/polygon/polygon.hpp>
#ifdef _MSC_VER
// Suppress warning C4146: unary minus operator applied to unsigned type, result still unsigned
#pragma warning(push)
#pragma warning(disable : 4146)
#endif // _MSC_VER
#include <boost/polygon/voronoi.hpp>
#ifdef _MSC_VER
#pragma warning(pop)
#endif // _MSC_VER

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

#include "libslic3r/PortableRandom.hpp"

#if defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>
#endif

namespace Slic3r::Geometry {

// The big integer that Boost's Voronoi builder computes the circle events with when doubles are not exact enough.
//
// Generating the walls spent a third of its time in Boost's own extended_int<64>, which copies its 64 chunks of 32 bits
// on each operation, however few are in use, and multiplies them one by one. This class counts the same chunks, so it
// rounds to the same doubles and gives the same diagrams, but it keeps them in words of 64 bits, copies only the words in
// use, and has a short way for the numbers of one word that most of the products are made of.
class VoronoiInt
{
public:
    static constexpr size_t max_chunks = 64;

    VoronoiInt() {}
    VoronoiInt(int32_t value) : VoronoiInt(int64_t(value)) {}
    VoronoiInt(int64_t value)
    {
        m_words[0] = value < 0 ? 0 - uint64_t(value) : uint64_t(value);
        const int32_t size = m_words[0] >> 32 ? 2 : m_words[0] ? 1 : 0;
        m_count = value < 0 ? -size : size;
    }
    VoronoiInt(const VoronoiInt &other) { *this = other; }
    VoronoiInt &operator=(const VoronoiInt &other)
    {
        m_count = other.m_count;
        // In steps of a fixed size, as they compile to plain loads and stores.
        constexpr size_t step = 2;
        static_assert(max_words % step == 0);
        for (size_t i = 0; i < other.words(); i += step)
            std::memmove(m_words + i, other.m_words + i, step * sizeof(uint64_t));
        return *this;
    }

    // The number of chunks in use, negative for a negative number.
    int32_t  count() const { return m_count; }
    size_t   size() const { return size_t(m_count < 0 ? -m_count : m_count); }
    // The lowest chunk first.
    uint32_t chunk(size_t i) const { return uint32_t(m_words[i / 2] >> (i % 2 * 32)); }

    VoronoiInt operator-() const
    {
        VoronoiInt out(*this);
        out.m_count = -out.m_count;
        return out;
    }

    VoronoiInt operator+(const VoronoiInt &other) const { return add(*this, other, other.m_count); }
    VoronoiInt operator-(const VoronoiInt &other) const { return add(*this, other, -other.m_count); }

    VoronoiInt operator*(const VoronoiInt &other) const
    {
        VoronoiInt out;
        if (m_count == 0 || other.m_count == 0)
            return out;
        const size_t size = this->size() + other.size();
        if (size <= 4 && this->words() == 1 && other.words() == 1) {
            uint64_t high = 0;
            out.m_words[0] = multiply_add(m_words[0], other.m_words[0], 0, high);
            out.m_words[1] = high;
            out.m_count    = int32_t(size - (out.chunk(size - 1) == 0));
        } else
            out.set_product(*this, other);
        if ((m_count > 0) != (other.m_count > 0))
            out.m_count = -out.m_count;
        return out;
    }
    VoronoiInt operator*(int32_t other) const { return *this * VoronoiInt(other); }
    VoronoiInt operator*(int64_t other) const { return *this * VoronoiInt(other); }

    // The number is about first * 2^second: first holds the three highest chunks.
    std::pair<double, int> p() const
    {
        constexpr double chunk_range = 4294967296.;
        const size_t     size        = this->size();
        double           value       = 0.;
        for (size_t i = 0; i < std::min<size_t>(size, 3); ++i)
            value = value * chunk_range + double(this->chunk(size - 1 - i));
        return { m_count < 0 ? -value : value, size > 3 ? int(size - 3) * 32 : 0 };
    }

private:
    static constexpr size_t max_words = max_chunks / 2;

    size_t words() const { return (this->size() + 1) / 2; }

    // a + b, with the sign of b taken from count_b.
    static VoronoiInt add(const VoronoiInt &a, const VoronoiInt &b, int32_t count_b)
    {
        VoronoiInt out;
        if (a.m_count == 0 || count_b == 0) {
            out = count_b == 0 ? a : b;
            if (count_b != 0)
                out.m_count = count_b;
            return out;
        }
        (a.m_count > 0) == (count_b > 0) ? out.set_sum(a, b) : out.set_difference(a, b);
        if (a.m_count < 0)
            out.m_count = -out.m_count;
        return out;
    }

    // These work with the magnitudes, and leave this number positive when a is the greater one.
    void set_sum(const VoronoiInt &a, const VoronoiInt &b)
    {
        const VoronoiInt &longer  = a.size() < b.size() ? b : a;
        const VoronoiInt &shorter = a.size() < b.size() ? a : b;
        size_t            size    = longer.size();
        const size_t      words = longer.words(), words_shorter = shorter.words();
        uint64_t          carry = 0;
        size_t            i     = 0;
        for (; i < words_shorter; ++i) {
            const uint64_t partial = longer.m_words[i] + carry;
            m_words[i] = partial + shorter.m_words[i];
            carry      = uint64_t(partial < carry) + uint64_t(m_words[i] < partial);
        }
        for (; i < words; ++i) {
            m_words[i] = longer.m_words[i] + carry;
            carry      = m_words[i] < carry;
        }
        if (size % 2 != 0)
            size += (m_words[words - 1] >> 32) != 0;
        else if (carry != 0 && size != max_chunks)
            m_words[size++ / 2] = carry;
        m_count = int32_t(size);
    }

    void set_difference(const VoronoiInt &a, const VoronoiInt &b)
    {
        size_t size_a = a.size(), size_b = b.size();
        bool   a_is_greater = size_a > size_b;
        if (size_a == size_b) {
            // Leave out the highest chunks that are the same.
            size_t word = a.words();
            while (word > 0 && a.m_words[word - 1] == b.m_words[word - 1])
                --word;
            if (word == 0) {
                m_count = 0;
                return;
            }
            const uint64_t word_a = a.m_words[word - 1], word_b = b.m_words[word - 1];
            size_a = size_b = 2 * word - ((word_a ^ word_b) >> 32 == 0);
            a_is_greater    = word_a > word_b;
        }
        const uint64_t *greater       = a_is_greater ? a.m_words : b.m_words;
        const uint64_t *smaller       = a_is_greater ? b.m_words : a.m_words;
        size_t          size          = a_is_greater ? size_a : size_b;
        const size_t    words         = (size + 1) / 2;
        const size_t    words_smaller = ((a_is_greater ? size_b : size_a) + 1) / 2;
        uint64_t        borrow        = 0;
        size_t          i             = 0;
        for (; i < words_smaller; ++i) {
            const uint64_t partial = greater[i] - smaller[i];
            const uint64_t borrows = uint64_t(greater[i] < smaller[i]) + uint64_t(partial < borrow);
            m_words[i] = partial - borrow;
            borrow     = borrows;
        }
        for (; i < words; ++i) {
            const uint64_t word = greater[i];
            m_words[i] = word - borrow;
            borrow     = word < borrow;
        }
        // The unused half of the last word stays empty.
        if (size % 2 != 0)
            m_words[words - 1] &= 0xffffffff;
        // Like extended_int, drops one empty chunk at most: p() rounds by the number of chunks.
        size -= this->chunk(size - 1) == 0;
        m_count = a_is_greater ? int32_t(size) : -int32_t(size);
    }

    void set_product(const VoronoiInt &a, const VoronoiInt &b)
    {
        // The inner loop is the long one.
        const VoronoiInt &longer  = a.size() < b.size() ? b : a;
        const VoronoiInt &shorter = a.size() < b.size() ? a : b;
        const size_t      words_longer = longer.words(), words_shorter = shorter.words();
        // Like extended_int, a product too long for the chunks loses the highest ones.
        const size_t words = std::min(words_longer + words_shorter, max_words);
        for (size_t i = 0; i < words_shorter; ++i) {
            const uint64_t factor = shorter.m_words[i];
            const size_t   end    = std::min(words_longer, words - i);
            uint64_t       carry  = 0;
            for (size_t j = 0; j < end; ++j)
                m_words[i + j] = multiply_add(factor, longer.m_words[j], i == 0 ? 0 : m_words[i + j], carry);
            if (i + words_longer < words)
                m_words[i + words_longer] = carry;
        }
        size_t size = a.size() + b.size();
        if (size > max_chunks)
            size = max_chunks;
        else
            size -= this->chunk(size - 1) == 0;
        m_count = int32_t(size);
    }

    // The low 64 bits of a * b + c + carry; the high ones go to carry.
    static uint64_t multiply_add(uint64_t a, uint64_t b, uint64_t c, uint64_t &carry)
    {
#ifdef __SIZEOF_INT128__
        const unsigned __int128 sum = (unsigned __int128)(a) * b + c + carry;
        carry = uint64_t(sum >> 64);
        return uint64_t(sum);
#else
#if defined(_MSC_VER) && defined(_M_X64)
        uint64_t high;
        uint64_t low = _umul128(a, b, &high);
#else
        uint64_t low;
        uint64_t high = portable::detail::multiply_high(a, b, low);
#endif
        low += c;
        high += low < c;
        low += carry;
        high += low < carry;
        carry = high;
        return low;
#endif
    }

    // The lowest word first. An odd number of chunks leaves the high half of the last word in use empty.
    uint64_t m_words[max_words];
    int32_t  m_count { 0 };
};

// Boost's Voronoi builder tests the signs through these.
inline bool is_pos(const VoronoiInt &value) { return value.count() > 0; }
inline bool is_neg(const VoronoiInt &value) { return value.count() < 0; }
inline bool is_zero(const VoronoiInt &value) { return value.count() == 0; }

// A double with an exponent of its own, for the square roots of the circle events: it computes the same as Boost's
// extended_exponent_fpt, without the calls to frexp() and ldexp() that took about as long as the multiplications.
class VoronoiFloat
{
public:
    explicit VoronoiFloat(double value, int exponent = 0)
    {
        uint64_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        const int biased = int(bits >> 52) & 0x7ff;
        if (biased != 0 && biased != 0x7ff) {
            // Like frexp(), leaves a fraction between 0.5 and 1.
            bits = (bits & ~(uint64_t(0x7ff) << 52)) | (uint64_t(1022) << 52);
            std::memcpy(&m_fraction, &bits, sizeof(bits));
            m_exponent = biased - 1022;
        } else
            m_fraction = std::frexp(value, &m_exponent);
        m_exponent += exponent;
    }

    double fraction() const { return m_fraction; }
    int    exponent() const { return m_exponent; }
    double d() const { return scale(m_fraction, m_exponent); }

    VoronoiFloat operator-() const
    {
        VoronoiFloat out(*this);
        out.m_fraction = -out.m_fraction;
        return out;
    }
    VoronoiFloat operator+(const VoronoiFloat &other) const
    {
        // Too small to change the other one.
        constexpr int max_difference = 54;
        const int     difference     = m_exponent - other.m_exponent;
        if (m_fraction == 0. || difference < -max_difference)
            return other;
        if (other.m_fraction == 0. || difference > max_difference)
            return *this;
        return difference >= 0 ? VoronoiFloat(scale(m_fraction, difference) + other.m_fraction, other.m_exponent) :
                                 VoronoiFloat(scale(other.m_fraction, -difference) + m_fraction, m_exponent);
    }
    VoronoiFloat operator-(const VoronoiFloat &other) const { return *this + -other; }
    VoronoiFloat operator*(const VoronoiFloat &other) const { return VoronoiFloat(m_fraction * other.m_fraction, m_exponent + other.m_exponent); }
    VoronoiFloat operator/(const VoronoiFloat &other) const { return VoronoiFloat(m_fraction / other.m_fraction, m_exponent - other.m_exponent); }

    VoronoiFloat sqrt() const
    {
        const int odd = m_exponent & 1;
        return VoronoiFloat(std::sqrt(odd ? m_fraction * 2. : m_fraction), (m_exponent - odd) >> 1);
    }

    // value * 2^exponent
    static double scale(double value, int exponent)
    {
        if (exponent < -1022 || exponent > 1023)
            return std::ldexp(value, exponent);
        const uint64_t bits = uint64_t(exponent + 1023) << 52;
        double         power;
        std::memcpy(&power, &bits, sizeof(power));
        return value * power;
    }

private:
    double m_fraction;
    int    m_exponent;
};

inline bool         is_pos(const VoronoiFloat &value) { return value.fraction() > 0.; }
inline bool         is_neg(const VoronoiFloat &value) { return value.fraction() < 0.; }
inline bool         is_zero(const VoronoiFloat &value) { return value.fraction() == 0.; }
inline VoronoiFloat get_sqrt(const VoronoiFloat &value) { return value.sqrt(); }

// Boost's types for integer coordinates, with VoronoiInt in place of extended_int and VoronoiFloat in place of extended_exponent_fpt.
struct VoronoiBaseTypes : boost::polygon::detail::voronoi_ctype_traits<boost::polygon::detail::int32>
{
    using big_int_type = VoronoiInt;
    using efpt_type    = VoronoiFloat;
    struct to_fpt_converter_type : boost::polygon::detail::type_converter_fpt
    {
        using boost::polygon::detail::type_converter_fpt::operator();
        double operator()(const VoronoiInt &value) const
        {
            const auto [fraction, exponent] = value.p();
            return VoronoiFloat::scale(fraction, exponent);
        }
        double operator()(const VoronoiFloat &value) const { return value.d(); }
    };
    struct to_efpt_converter_type
    {
        efpt_type operator()(const VoronoiInt &value) const
        {
            const auto [fraction, exponent] = value.p();
            return efpt_type(fraction, exponent);
        }
    };
};

// The same types under another name, for which the circle events below take the place of Boost's.
struct VoronoiTypes : VoronoiBaseTypes
{};

// Circle events between segments, which are most of the ones that need exact numbers. They evaluate the expressions of
// Boost's mp_circle_formation_functor in the same order, so they round the same, but they compute each part only once.
template<typename Site, typename Circle>
class VoronoiCircleEvents : public boost::polygon::detail::voronoi_predicates<VoronoiBaseTypes>::mp_circle_formation_functor<Site, Circle>
{
    using Base = typename boost::polygon::detail::voronoi_predicates<VoronoiBaseTypes>::template mp_circle_formation_functor<Site, Circle>;

public:
    // A point and two segments.
    void pss(const Site &site1, const Site &site2, const Site &site3, int point_index, Circle &c_event,
             bool recompute_c_x = true, bool recompute_c_y = true, bool recompute_lower_x = true)
    {
        const auto      &start1 = site2.point1(), &end1 = site2.point0();
        const auto      &start2 = site3.point0(), &end2 = site3.point1();
        const VoronoiInt a[2]        = { difference(end1.x(), start1.x()), difference(end2.x(), start2.x()) };
        const VoronoiInt b[2]        = { difference(end1.y(), start1.y()), difference(end2.y(), start2.y()) };
        const VoronoiInt orientation = a[1] * b[0] - a[0] * b[1];
        if (is_zero(orientation)) {
            Base::pss(site1, site2, site3, point_index, c_event, recompute_c_x, recompute_c_y, recompute_lower_x);
            return;
        }

        const VoronoiInt c[2] = { b[0] * end1.x() - a[0] * end1.y(), a[1] * end2.y() - b[1] * end2.x() };
        const VoronoiInt ix = a[0] * c[1] + a[1] * c[0];
        const VoronoiInt iy = b[0] * c[1] + b[1] * c[0];
        const VoronoiInt dx = ix - orientation * site1.x();
        const VoronoiInt dy = iy - orientation * site1.y();
        if (is_zero(dx) && is_zero(dy)) {
            const double denom = to_double(orientation);
            const double c_x   = to_double(ix) / denom;
            const double c_y   = to_double(iy) / denom;
            c_event = Circle(c_x, c_y, c_x);
            return;
        }

        const bool       negate = (point_index == 2) != is_neg(orientation);
        const VoronoiInt along[2] = { dx * a[0] + dy * b[0], dx * a[1] + dy * b[1] };
        const VoronoiInt distance = dx * dx + dy * dy;
        const PssRoots   roots(a, b, (a[0] * dy - b[0] * dx) * (a[1] * dy - b[1] * dx) * -2);
        const double     temp  = PssSum(roots, -along[1], -along[0], negate ? VoronoiInt(-1) : VoronoiInt(1)).value().d();
        const double     denom = temp * to_double(orientation);

        if (recompute_c_y) {
            const PssSum sum(roots, b[1] * distance - iy * along[1], b[0] * distance - iy * along[0], negate ? -iy : iy);
            c_event.y(sum.value().d() / denom);
        }
        if (recompute_c_x || recompute_lower_x) {
            const PssSum sum(roots, a[1] * distance - ix * along[1], a[0] * distance - ix * along[0], negate ? -ix : ix);
            if (recompute_c_x)
                c_event.x(sum.value().d() / denom);
            if (recompute_lower_x)
                c_event.lower_x(sum.value_plus(orientation * distance * (temp < 0. ? -1 : 1)).d() / denom);
        }
    }

    // Three segments.
    void sss(const Site &site1, const Site &site2, const Site &site3, Circle &c_event,
             bool recompute_c_x = true, bool recompute_c_y = true, bool recompute_lower_x = true)
    {
        const Site *sites[3] = { &site1, &site2, &site3 };
        VoronoiInt  a[3], b[3], c[3];
        for (int i = 0; i < 3; ++i) {
            const Site &site = *sites[i];
            a[i] = difference(site.x1(), site.x0());
            b[i] = difference(site.y1(), site.y0());
            c[i] = int64_t(site.x0()) * int64_t(site.y1()) - int64_t(site.y0()) * int64_t(site.x1());
        }
        const Root root0(a[0] * a[0] + b[0] * b[0]), root1(a[1] * a[1] + b[1] * b[1]), root2(a[2] * a[2] + b[2] * b[2]);
        const Root root01(root0.square * root1.square);
        VoronoiInt factors[3];
        const auto cross = [&factors](const VoronoiInt(&u)[3], const VoronoiInt(&v)[3]) {
            for (int i = 0; i < 3; ++i) {
                const int j = (i + 1) % 3, k = (i + 2) % 3;
                factors[i] = u[j] * v[k] - u[k] * v[j];
            }
        };
        const auto sum = [&]() { return sum3({ factors[0], root0 }, { factors[1], root1 }, { factors[2], root2 }, root01); };

        cross(a, b);
        const double denom = sum().d();
        if (recompute_c_y) {
            cross(b, c);
            c_event.y(sum().d() / denom);
        }
        if (recompute_c_x || recompute_lower_x) {
            cross(a, c);
            if (recompute_c_x)
                c_event.x(sum().d() / denom);
            if (recompute_lower_x) {
                const VoronoiInt last = factors[0] * b[0] + factors[1] * b[1] + factors[2] * b[2];
                c_event.lower_x(sum4({ factors[0], root0 }, { factors[1], root1 }, { factors[2], root2 }, last, root01).d() / denom);
            }
        }
    }

private:
    static VoronoiInt   difference(int64_t a, int64_t b) { return VoronoiInt(a - b); }
    static double       to_double(const VoronoiInt &value) { return VoronoiBaseTypes::to_fpt_converter_type()(value); }
    static VoronoiFloat to_float(const VoronoiInt &value) { return VoronoiBaseTypes::to_efpt_converter_type()(value); }

    template<typename T> static bool same_sign(const T &a, const T &b) { return (!is_neg(a) && !is_neg(b)) || (!is_pos(a) && !is_pos(b)); }

    // A square with its root.
    struct Root
    {
        explicit Root(const VoronoiInt &square) : square(square), root(to_float(square).sqrt()) {}
        VoronoiInt   square;
        VoronoiFloat root;
    };

    // factor * root
    struct Term
    {
        Term(const VoronoiInt &factor, const Root &root) : factor(factor), root(root), value(to_float(factor) * root.root) {}
        VoronoiInt squared() const { return factor * factor * root.square; }

        const VoronoiInt &factor;
        const Root       &root;
        VoronoiFloat      value;
    };

    static const Root &one()
    {
        static const Root one(VoronoiInt(1));
        return one;
    }

    // The sums avoid a difference of rounded numbers: a + b is also (a^2 - b^2) / (a - b), whose numerator is exact.
    static VoronoiFloat sum2(const Term &a, const Term &b)
    {
        return same_sign(a.value, b.value) ? a.value + b.value : to_float(a.squared() - b.squared()) / (a.value - b.value);
    }

    // root_ab holds the product of the squares of a and b.
    static VoronoiFloat sum3(const Term &a, const Term &b, const Term &c, const Root &root_ab) { return sum3(sum2(a, b), a, b, c, root_ab); }
    static VoronoiFloat sum3(const VoronoiFloat &sum_ab, const Term &a, const Term &b, const Term &c, const Root &root_ab)
    {
        if (same_sign(sum_ab, c.value))
            return sum_ab + c.value;
        const VoronoiInt whole = a.squared() + b.squared() - c.squared();
        const VoronoiInt mixed = a.factor * b.factor * 2;
        return sum2({ whole, one() }, { mixed, root_ab }) / (sum_ab - c.value);
    }

    // a + b + c + d
    static VoronoiFloat sum4(const Term &a, const Term &b, const Term &c, const VoronoiInt &d, const Root &root_ab)
    {
        const VoronoiFloat sum_ab = sum2(a, b);
        const VoronoiFloat sum_cd = sum2(c, { d, one() });
        if (same_sign(sum_ab, sum_cd))
            return sum_ab + sum_cd;
        const VoronoiInt whole    = a.squared() + b.squared() - c.squared() - d * d;
        const VoronoiInt mixed_ab = a.factor * b.factor * 2;
        const VoronoiInt mixed_cd = c.factor * d * -2;
        return sum3({ whole, one() }, { mixed_ab, root_ab }, { mixed_cd, c.root }, root_ab) / (sum_ab - sum_cd);
    }

    // The roots shared by the sums of a point and two segments.
    struct PssRoots
    {
        PssRoots(const VoronoiInt (&a)[2], const VoronoiInt (&b)[2], const VoronoiInt &scale)
            : first(a[0] * a[0] + b[0] * b[0]), second(a[1] * a[1] + b[1] * b[1]), both(first.square * second.square), dot(a[0] * a[1] + b[0] * b[1])
            , scale(scale), nested(sum2({ one().square, both }, { dot, one() }).sqrt())
        {}
        Root         first, second, both;
        VoronoiInt   dot;
        Root         scale;
        // sqrt(sqrt(first * second) + dot)
        VoronoiFloat nested;
    };

    // a * sqrt(first) + b * sqrt(second) + c * sqrt(scale) * nested
    class PssSum
    {
    public:
        PssSum(const PssRoots &roots, const VoronoiInt &a, const VoronoiInt &b, const VoronoiInt &c)
            : m_roots(roots), m_a(a), m_b(b), m_c(c), m_term_a(m_a, roots.first), m_term_b(m_b, roots.second)
            , m_sum_ab(sum2(m_term_a, m_term_b)), m_nested(to_float(m_c) * roots.scale.root * roots.nested)
        {}
        // The terms refer to the numbers of this object.
        PssSum(const PssSum &) = delete;
        PssSum &operator=(const PssSum &) = delete;

        VoronoiFloat value() const
        {
            if (same_sign(m_sum_ab, m_nested))
                return m_sum_ab + m_nested;
            const VoronoiInt scaled = m_c * m_c * m_roots.scale.square;
            const VoronoiInt whole  = m_term_a.squared() + m_term_b.squared() - scaled * m_roots.dot;
            const VoronoiInt mixed  = m_a * m_b * 2 - scaled;
            return sum2({ whole, one() }, { mixed, m_roots.both }) / (m_sum_ab - m_nested);
        }

        // The value plus a number other than zero.
        VoronoiFloat value_plus(const VoronoiInt &d) const
        {
            const Term         term_d(d, one());
            const VoronoiFloat sum_abd = sum3(m_sum_ab, m_term_a, m_term_b, term_d, m_roots.both);
            if (same_sign(sum_abd, m_nested))
                return sum_abd + m_nested;
            const VoronoiInt c_squared = m_c * m_c;
            const VoronoiInt factor_a  = d * m_a * 2;
            const VoronoiInt factor_b  = d * m_b * 2;
            const VoronoiInt whole     = m_term_a.squared() + m_term_b.squared() + d * d - c_squared * m_roots.dot * m_roots.scale.square;
            const VoronoiInt mixed     = m_a * m_b * 2 - c_squared * m_roots.scale.square;
            const Term         a(factor_a, m_roots.first), b(factor_b, m_roots.second);
            const VoronoiFloat left    = sum2(a, b);
            const VoronoiFloat right   = sum2({ whole, one() }, { mixed, m_roots.both });
            return (same_sign(left, right) ? left + right : this->conjugate(a, b, whole, mixed) / (left - right)) / (sum_abd - m_nested);
        }

    private:
        // (a + b)^2 - (whole + mixed * sqrt(first * second))^2
        VoronoiFloat conjugate(const Term &a, const Term &b, const VoronoiInt &whole, const VoronoiInt &mixed) const
        {
            const VoronoiInt outer = a.squared() + b.squared() - whole * whole - mixed * mixed * m_roots.first.square * m_roots.second.square;
            const VoronoiInt inner = (a.factor * b.factor - whole * mixed) * 2;
            return sum2({ outer, one() }, { inner, m_roots.both });
        }

        const PssRoots    &m_roots;
        const VoronoiInt   m_a, m_b, m_c;
        const Term         m_term_a, m_term_b;
        const VoronoiFloat m_sum_ab, m_nested;
    };
};

} // namespace Slic3r::Geometry

namespace boost::polygon::detail {
template<>
template<typename Site, typename Circle>
class voronoi_predicates<Slic3r::Geometry::VoronoiTypes>::mp_circle_formation_functor : public Slic3r::Geometry::VoronoiCircleEvents<Site, Circle>
{};
} // namespace boost::polygon::detail

namespace Slic3r::Geometry {

using VoronoiBuilder = boost::polygon::voronoi_builder<boost::polygon::detail::int32, VoronoiTypes>;

} // namespace Slic3r::Geometry
