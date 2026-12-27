#include "builtin_temporal.h"

/**
 * Divide rounding towards negative infinity.
 * @param a (i64)
 * @param b (i64)
 * @return (i64)
 */
static i64 div_floor(i64 a, i64 b) {
    i64 q = a / b;
    return q - (a % b != 0 && (a < 0) != (b < 0));
}

/**
 * Remainder of div_floor(), which has the sign of b.
 * @param a (i64)
 * @param b (i64)
 * @return (i64)
 */
static i64 fmod_(i64 a, i64 b) { return a - div_floor(a, b) * b; }

/**
 * Whether y is a leap year of the ISO calendar.
 * @param y (i64)
 * @return (bool)
 */
static bool iso_leap(i64 y) { return !(y & 3) && (y % 100 || !(y % 400)); }

/**
 * Days since 1970-01-01 of an ISO date; d may lie outside of the month.
 * @param y (i64)
 * @param m (int)
 * @param d (i64)
 * @return (i64)
 */
i64 iso_days(i64 y, int m, i64 d) {
    y -= m <= 2;
    i64 era = div_floor(y, 400), yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy + d - 1 - 719468;
}

/**
 * Convert days since 1970-01-01 to an ISO date.
 * @param z (i64)
 * @return (IsoDate)
 */
IsoDate iso_from_days(i64 z) {
    z += 719468;
    i64 era = div_floor(z, 146097), doe = z - era * 146097,
        yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365,
        doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    int m = (int)(mp < 10 ? mp + 3 : mp - 9);
    return (IsoDate){(i32)(yoe + era * 400 + (m <= 2)), m, (i32)(doy - (153 * mp + 2) / 5 + 1)};
}

/**
 * Number of days of month m, 1 to 12, of an ISO year.
 * @param y (i64)
 * @param m (int)
 * @return (int)
 */
int iso_month_len(i64 y, int m) { return m == 2 ? 28 + iso_leap(y) : 30 + ((m + (m > 7)) & 1); }

/**
 * Day of the week from 1 for Monday to 7 for Sunday.
 * @param days (i64)
 * @return (int)
 */
int iso_weekday(i64 days) { return (int)fmod_(days + 3, 7) + 1; }

typedef struct Luni {
    Cal cal;
    i64 year, start;
    int n, leap;
    u8 len[13];
} Luni;

#define SYNODIC 29.530588861
#define TROPICAL 365.24219

/**
 * Day of mean new moon k.
 * @param k (i64)
 * @return (i64)
 */
static i64 mean_moon(i64 k) { return (i64)floor(10963.093 + (f64)k * SYNODIC); }

/**
 * Day of mean solar term j of year y, a twelfth of a tropical year apart.
 * @param y (i64)
 * @param j (int)
 * @return (i64)
 */
static i64 mean_term(i64 y, int j) {
    return (i64)floor(10947.656 + (f64)(y - 1999) * TROPICAL + j * TROPICAL / 12);
}

/**
 * Index of the last mean new moon on or before a day.
 * @param day (i64)
 * @return (i64)
 */
static i64 moon_before(i64 day) {
    i64 k = (i64)floor(((f64)day - 10963.093) / SYNODIC) + 2;
    while (mean_moon(k) > day)
        k--;
    return k;
}

/**
 * Index of the mean new moon that starts a Chinese year, with its leap month and length.
 * Outside 1900..2100 the calendar is only a projection by mean moons and terms.
 * @param y (i64)
 * @param leap (int*)
 * @param n (int*)
 * @return (i64)
 */
static i64 mean_year(i64 y, int* leap, int* n) {
    i64 k = moon_before(mean_term(y - 1, 0)), k2 = moon_before(mean_term(y, 0));
    int lp = -1;
    if (k2 - k == 13)
        for (int i = 1; i < 13 && lp < 0; i++) {
            i64 a = mean_moon(k + i), b = mean_moon(k + i + 1);
            bool has = false;
            for (int j = 1; j <= 12; j++) {
                i64 t = mean_term(y - 1, j);
                has |= t >= a && t < b;
            }
            if (!has)
                lp = i;
        }
    int first = lp == 1 || lp == 2 ? 3 : 2;
    if (leap)
        *leap = lp > 2 ? lp - first : -1;
    i64 k3 = 0;
    if (n) {
        k3 = mean_year(y + 1, NULL, NULL);
        *n = (int)(k3 - (k + first));
        if (*leap < 0 && *n == 13)
            *leap = 11 + (int)0;
    }
    return k + first;
}

/**
 * Return the months of a Chinese or Korean year, from tables for 1900 to 2100; valid shortly.
 * @param c (Cal)
 * @param y (i64)
 * @return (const Luni*)
 */
static const Luni* luni(Cal c, i64 y) {
    static _Thread_local Luni cache[16];
    Luni* l = &cache[(u64)(y * 2 + c) & 15];
    if (l->n && l->cal == c && l->year == y)
        return l;
    const u32* tab = c == CAL_CHINESE ? intl_chinese : intl_dangi;
    l->cal         = c;
    l->year        = y;
    if (y >= 1900 && y <= 2100) {
        u32 v    = tab[y - 1900];
        l->leap  = v >> 13 & 15;
        l->n     = l->leap ? 13 : 12;
        l->start = iso_days(y, 1, 1) + (v >> 17);
        for (int i = 0; i < l->n; i++)
            l->len[i] = (u8)(29 + (v >> i & 1));
        return l;
    }
    int lp, n;
    i64 k    = mean_year(y, &lp, &n);
    l->n     = n;
    l->start = mean_moon(k);
    if (n == 13 && lp < 0)
        lp = 12;
    l->leap = n == 13 ? lp : 0;
    if (y == 2101)
        l->start = iso_days(2100, 1, 1) + (tab[200] >> 17) + 29 * (tab[200] >> 13 & 15 ? 13 : 12) +
                   __builtin_popcount(tab[200] & 0x1fff);
    i64 at = l->start;
    for (int i = 0; i < n; i++) {
        i64 next =
            i + 1 == n && y == 1899 ? iso_days(1900, 1, 1) + (tab[0] >> 17) : mean_moon(k + i + 1);
        l->len[i] = (u8)(next - at);
        at        = next;
    }
    return l;
}

/**
 * Whether y is a Hebrew leap year of 13 months.
 * @param y (i64)
 * @return (bool)
 */
static bool hebrew_leap(i64 y) { return fmod_(7 * y + 1, 19) < 7; }

/**
 * Day of the Hebrew new year by the molad, before the rules on year lengths.
 * @param y (i64)
 * @return (i64)
 */
static i64 hebrew_new_year(i64 y) {
    i64 months = div_floor(235 * y - 234, 19), parts = 12084 + 13753 * months,
        day = 29 * months + div_floor(parts, 25920);
    return fmod_(3 * (day + 1), 7) < 3 ? day + 1 : day;
}

/**
 * First day of a Hebrew year in days since 1970-01-01.
 * @param y (i64)
 * @return (i64)
 */
static i64 hebrew_start(i64 y) {
    i64 a = hebrew_new_year(y - 1), b = hebrew_new_year(y), c = hebrew_new_year(y + 1);
    return b + (c - b == 356 ? 2 : b - a == 382 ? 1 : 0) - 1373428 - 719163 + 1;
}

/**
 * Whether y has 355 days in the tabular Islamic calendar.
 * @param y (i64)
 * @return (bool)
 */
static bool islamic_leap(i64 y) { return fmod_(14 + 11 * y, 30) < 11; }

/**
 * First day of a tabular Islamic year counted from the given epoch.
 * @param y (i64)
 * @param epoch (i64)
 * @return (i64)
 */
static i64 islamic_start(i64 y, i64 epoch) {
    return epoch + 354 * (y - 1) + div_floor(3 + 11 * y, 30);
}

#define CIVIL_EPOCH (227015 - 719163)

/**
 * Whether the 33-year rule is a day off after Persian year y.
 * @param y (i64)
 * @return (bool)
 */
static bool persian_shifted(i64 y) {
    int lo = 0, hi = intl_npersian_shift;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (intl_persian_shift[m] < y)
            lo = m + 1;
        else
            hi = m;
    }
    return lo < intl_npersian_shift && intl_persian_shift[lo] == y;
}

/**
 * Number to add to an ISO year for calendars that only count years differently.
 * @param c (Cal)
 * @return (int)
 */
static int year_offset(Cal c) { return c == CAL_BUDDHIST ? 543 : c == CAL_ROC ? -1911 : 0; }

/**
 * First day of a calendar's year in days since 1970-01-01.
 * @param c (Cal)
 * @param y (i64)
 * @return (i64)
 */
static i64 year_start(Cal c, i64 y) {
    switch (c) {
    case CAL_COPTIC:
        return 103605 - 719163 + 365 * (y - 1) + div_floor(y, 4);
    case CAL_ETHIOPIC:
        return 2796 - 719163 + 365 * (y - 1) + div_floor(y, 4);
    case CAL_ETHIOAA:
        return year_start(CAL_ETHIOPIC, y - 5500);
    case CAL_INDIAN:
        return iso_days(y + 78, 3, 22 - iso_leap(y + 78));
    case CAL_PERSIAN:
        return -492268 + 365 * (y - 1) + div_floor(8 * y + 21, 33) - persian_shifted(y - 1);
    case CAL_HEBREW:
        return hebrew_start(y);
    case CAL_ISLAMIC_CIVIL:
        return islamic_start(y, CIVIL_EPOCH);
    case CAL_ISLAMIC_TBLA:
        return islamic_start(y, CIVIL_EPOCH - 1);
    case CAL_UMALQURA: {
        if (y < 1300 || y > 1600)
            return islamic_start(y, CIVIL_EPOCH);
        static _Thread_local i32 start[301];
        if (!start[0]) {
            i32 d = intl_umalqura_start;
            for (int i = 0; i < 301; i++) {
                start[i] = d;
                d += 348 + __builtin_popcount(intl_umalqura[i]);
            }
        }
        return start[y - 1300];
    }
    case CAL_CHINESE:
    case CAL_DANGI:
        return luni(c, y)->start;
    default:
        return iso_days(y - year_offset(c), 1, 1);
    }
}

/**
 * Number of months of a year.
 * @param c (Cal)
 * @param y (i64)
 * @return (int)
 */
int cal_months(Cal c, i64 y) {
    switch (c) {
    case CAL_COPTIC:
    case CAL_ETHIOPIC:
    case CAL_ETHIOAA:
        return 13;
    case CAL_HEBREW:
        return hebrew_leap(y) ? 13 : 12;
    case CAL_CHINESE:
    case CAL_DANGI:
        return luni(c, y)->n;
    default:
        return 12;
    }
}

/**
 * Number of days of month m, counted from 1, of a Hebrew year.
 * @param y (i64)
 * @param m (int)
 * @return (int)
 */
static int hebrew_month_len(i64 y, int m) {
    int len = (int)(hebrew_start(y + 1) - hebrew_start(y)), extra = len % 10;
    if (m == 2)
        return extra == 5 ? 30 : 29;
    if (m == 3)
        return extra == 3 ? 29 : 30;
    if (hebrew_leap(y)) {
        if (m == 6)
            return 30;
        if (m > 6)
            m--;
    }
    return 29 + (m & 1);
}

/**
 * Number of days of month m, counted from 1, of a year.
 * @param c (Cal)
 * @param y (i64)
 * @param m (int)
 * @return (int)
 */
int cal_month_len(Cal c, i64 y, int m) {
    switch (c) {
    case CAL_COPTIC:
    case CAL_ETHIOPIC:
    case CAL_ETHIOAA:
        return m < 13 ? 30 : 5 + (fmod_(y, 4) == 3);
    case CAL_INDIAN:
        return m == 1 ? 30 + iso_leap(y + 78) : m <= 6 ? 31 : 30;
    case CAL_PERSIAN:
        return m <= 6 ? 31 : m < 12 ? 30 : (int)(year_start(c, y + 1) - year_start(c, y)) - 336;
    case CAL_HEBREW:
        return hebrew_month_len(y, m);
    case CAL_UMALQURA:
        if (y >= 1300 && y <= 1600)
            return 29 + (intl_umalqura[y - 1300] >> (m - 1) & 1);
    case CAL_ISLAMIC_CIVIL:
    case CAL_ISLAMIC_TBLA:
        return m == 12 ? 29 + islamic_leap(y) : 29 + (m & 1);
    case CAL_CHINESE:
    case CAL_DANGI:
        return luni(c, y)->len[m - 1];
    default:
        return iso_month_len(y - year_offset(c), m);
    }
}

/**
 * Month code of month m of a year; *leap tells if it has the suffix L.
 * @param c (Cal)
 * @param y (i64)
 * @param m (int)
 * @param code (int*)
 * @param leap (bool*)
 * @return (void)
 */
void cal_month_code(Cal c, i64 y, int m, int* code, bool* leap) {
    int lp = c == CAL_HEBREW                      ? (hebrew_leap(y) ? 5 : 0)
             : c == CAL_CHINESE || c == CAL_DANGI ? luni(c, y)->leap
                                                  : 0;
    *leap  = lp && m == lp + 1;
    *code  = lp && m > lp ? m - 1 : m;
}

/**
 * Number of the month with a code in a year, 0 when that year has no such month.
 * @param c (Cal)
 * @param y (i64)
 * @param code (int)
 * @param leap (bool)
 * @return (int)
 */
int cal_month_of_code(Cal c, i64 y, int code, bool leap) {
    int lp = c == CAL_HEBREW                      ? (hebrew_leap(y) ? 5 : 0)
             : c == CAL_CHINESE || c == CAL_DANGI ? luni(c, y)->leap
                                                  : 0;
    if (leap)
        return lp == code && lp ? lp + 1 : 0;
    int m = lp && code > lp ? code + 1 : code;
    return m >= 1 && m <= cal_months(c, y) ? m : 0;
}

/**
 * Whether a month code occurs in any year of the calendar.
 * @param c (Cal)
 * @param code (int)
 * @param leap (bool)
 * @return (bool)
 */
bool cal_code_possible(Cal c, int code, bool leap) {
    if (leap)
        return c == CAL_HEBREW ? code == 5
                               : (c == CAL_CHINESE || c == CAL_DANGI) && code >= 1 && code <= 12;
    return code >= 1 &&
           code <= (c == CAL_COPTIC || c == CAL_ETHIOPIC || c == CAL_ETHIOAA ? 13 : 12);
}

/**
 * Largest day that a month code can have in any year.
 * @param c (Cal)
 * @param code (int)
 * @param leap (bool)
 * @return (int)
 */
int cal_max_day(Cal c, int code, bool leap) {
    switch (c) {
    case CAL_COPTIC:
    case CAL_ETHIOPIC:
    case CAL_ETHIOAA:
        return code == 13 ? 6 : 30;
    case CAL_INDIAN:
        return code <= 6 ? 31 : 30;
    case CAL_PERSIAN:
        return code <= 6 ? 31 : 30;
    case CAL_HEBREW:
        return leap || code == 2 || code == 3 ? 30 : 29 + (code & 1);
    case CAL_ISLAMIC_CIVIL:
    case CAL_ISLAMIC_TBLA:
        return code == 12 ? 30 : 29 + (code & 1);
    case CAL_UMALQURA:
    case CAL_CHINESE:
    case CAL_DANGI:
        return 30;
    default:
        return iso_month_len(1972, code);
    }
}

/**
 * Days since 1970-01-01 of a calendar date; month and day must exist.
 * @param c (Cal)
 * @param y (i64)
 * @param m (int)
 * @param d (int)
 * @return (i64)
 */
i64 cal_to_days(Cal c, i64 y, int m, int d) {
    if (c <= CAL_ROC)
        return iso_days(y - year_offset(c), m, d);
    i64 r = year_start(c, y) + d - 1;
    for (int i = 1; i < m; i++)
        r += cal_month_len(c, y, i);
    return r;
}

static const struct {
    i32 y;
    int m, d;
    const char* era;
    int index;
} jp[] = {{2019, 5, 1, "reiwa", 4},
          {1989, 1, 8, "heisei", 3},
          {1926, 12, 25, "showa", 2},
          {1912, 7, 30, "taisho", 1},
          {1873, 1, 1, "meiji", 0}};

/**
 * Whether years of the calendar can be given as era and eraYear.
 * @param c (Cal)
 * @return (bool)
 */
bool cal_has_eras(Cal c) { return c != CAL_ISO && c != CAL_CHINESE && c != CAL_DANGI; }

/**
 * Fill in the era of a calendar that counts its years backwards before year 1.
 * @param r (CalDate*)
 * @param after (const char*) era of the years from 1 on, with index 1
 * @param before (const char*) era of the years before, with index 0
 * @return (void)
 */
static void two_eras(CalDate* r, const char* after, const char* before) {
    r->era       = r->year > 0 ? after : before;
    r->era_index = r->year > 0;
    if (r->year <= 0)
        r->era_year = 1 - r->year;
}

/**
 * Fill in the Japanese era of a day; false when it is before the first one in the table.
 * @param r (CalDate*)
 * @param g (IsoDate)
 * @return (bool)
 */
static bool japanese_era(CalDate* r, IsoDate g) {
    for (size_t i = 0; i < ARRAY_LEN(jp); i++)
        if (g.y > jp[i].y ||
            (g.y == jp[i].y && (g.m > jp[i].m || (g.m == jp[i].m && g.d >= jp[i].d)))) {
            r->era       = jp[i].era;
            r->era_year  = g.y - (jp[i].index ? jp[i].y : 1868) + 1;
            r->era_index = jp[i].index;
            return true;
        }
    return false;
}

/**
 * Fill in the era of a date whose year is known; g is the same day in the ISO calendar.
 * @param c (Cal)
 * @param r (CalDate*)
 * @param g (IsoDate)
 * @return (void)
 */
static void set_era(Cal c, CalDate* r, IsoDate g) {
    r->era_year  = r->year;
    r->era_index = 0;
    switch (c) {
    case CAL_JAPANESE:
        if (japanese_era(r, g))
            return;
        two_eras(r, "ce", "bce");
        r->era_index -= 2;
        return;
    case CAL_GREGORY:
        two_eras(r, "ce", "bce");
        return;
    case CAL_ROC:
        two_eras(r, "roc", "broc");
        return;
    case CAL_ISLAMIC_CIVIL:
    case CAL_ISLAMIC_TBLA:
    case CAL_UMALQURA:
        two_eras(r, "ah", "bh");
        r->era_index = !r->era_index;
        return;
    case CAL_ETHIOPIC:
        r->era       = r->year > 0 ? "am" : "aa";
        r->era_index = r->year > 0;
        if (r->year <= 0)
            r->era_year = r->year + 5500;
        return;
    case CAL_BUDDHIST:
        r->era = "be";
        return;
    case CAL_COPTIC:
        r->era = "am";
        return;
    case CAL_ETHIOAA:
        r->era = "aa";
        return;
    case CAL_INDIAN:
        r->era = "shaka";
        return;
    case CAL_PERSIAN:
        r->era = "ap";
        return;
    case CAL_HEBREW:
        r->era = "am";
        return;
    default:
        r->era       = NULL;
        r->era_index = -1;
    }
}

/**
 * Convert an era and its year to the calendar's year; false when the era is unknown.
 * @param c (Cal)
 * @param e (Str)
 * @param y (i64)
 * @param out (i64*)
 * @return (bool)
 */
bool cal_era_year(Cal c, Str e, i64 y, i64* out) {
    *out    = y;
    bool bc = str_eq(e, S("bce")) || str_eq(e, S("bc")),
         ad = str_eq(e, S("ce")) || str_eq(e, S("ad"));
    switch (c) {
    case CAL_JAPANESE:
        for (size_t i = 0; i < ARRAY_LEN(jp); i++)
            if (str_eq(e, str_c(jp[i].era))) {
                *out = y + (jp[i].index ? jp[i].y : 1868) - 1;
                return true;
            }
    case CAL_GREGORY:
        if (bc)
            *out = 1 - y;
        return bc || ad;
    case CAL_ROC:
        if (str_eq(e, S("broc"))) {
            *out = 1 - y;
            return true;
        }
        return str_eq(e, S("roc"));
    case CAL_ISLAMIC_CIVIL:
    case CAL_ISLAMIC_TBLA:
    case CAL_UMALQURA:
        if (str_eq(e, S("bh"))) {
            *out = 1 - y;
            return true;
        }
        return str_eq(e, S("ah"));
    case CAL_ETHIOPIC:
        if (str_eq(e, S("aa"))) {
            *out = y - 5500;
            return true;
        }
        return str_eq(e, S("am"));
    case CAL_BUDDHIST:
        return str_eq(e, S("be"));
    case CAL_COPTIC:
    case CAL_HEBREW:
        return str_eq(e, S("am"));
    case CAL_ETHIOAA:
        return str_eq(e, S("aa"));
    case CAL_INDIAN:
        return str_eq(e, S("shaka"));
    case CAL_PERSIAN:
        return str_eq(e, S("ap"));
    default:
        return false;
    }
}

/**
 * Convert days since 1970-01-01 to all fields of a calendar date.
 * @param c (Cal)
 * @param days (i64)
 * @return (CalDate)
 */
CalDate cal_date(Cal c, i64 days) {
    CalDate r = {0};
    IsoDate g = iso_from_days(days);
    i64 y;
    if (c <= CAL_ROC) {
        y             = g.y + year_offset(c);
        r.month       = g.m;
        r.day         = g.d;
        r.day_of_year = (int)(days - iso_days(g.y, 1, 1)) + 1;
        r.year_len    = 365 + iso_leap(g.y);
        r.leap_year   = iso_leap(g.y);
    } else {
        i64 e = days - year_start(c, 1);

        y = c == CAL_CHINESE || c == CAL_DANGI
                ? g.y
                : 1 + (i64)floor((f64)e / (c >= CAL_ISLAMIC_CIVIL && c <= CAL_UMALQURA ? 354.36667
                                           : c == CAL_HEBREW                           ? 365.24682
                                                                                       : 365.25));
        while (year_start(c, y) > days)
            y--;
        while (year_start(c, y + 1) <= days)
            y++;
        i64 left      = days - year_start(c, y);
        r.day_of_year = (int)left + 1;
        r.year_len    = (int)(year_start(c, y + 1) - year_start(c, y));
        r.month       = 1;
        for (int n; left >= (n = cal_month_len(c, y, r.month)); r.month++)
            left -= n;
        r.day       = (int)left + 1;
        r.leap_year = c == CAL_HEBREW                      ? hebrew_leap(y)
                      : c == CAL_CHINESE || c == CAL_DANGI ? luni(c, y)->n == 13
                      : c >= CAL_ISLAMIC_CIVIL             ? r.year_len == 355
                                                           : r.year_len == 366;
    }
    r.year      = (i32)y;
    r.months    = cal_months(c, y);
    r.month_len = cal_month_len(c, y, r.month);
    cal_month_code(c, y, r.month, &r.code, &r.leap);
    set_era(c, &r, g);
    return r;
}

const char* const cal_ids[CAL_COUNT] = {
    "iso8601",      "gregory",          "japanese", "buddhist", "roc",    "coptic",
    "ethiopic",     "ethioaa",          "indian",   "persian",  "hebrew", "islamic-civil",
    "islamic-tbla", "islamic-umalqura", "chinese",  "dangi"};

/**
 * Find a calendar by its identifier or an alias, in any case; -1 when unknown.
 * @param id (Str)
 * @return (int)
 */
int cal_find(Str id) {
    for (int i = 0; i < CAL_COUNT; i++)
        if (str_ieq(id, str_c(cal_ids[i])))
            return i;
    return str_ieq(id, S("islamicc"))              ? CAL_ISLAMIC_CIVIL
           : str_ieq(id, S("ethiopic-amete-alem")) ? CAL_ETHIOAA
                                                   : -1;
}
