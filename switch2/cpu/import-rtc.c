// SPDX-License-Identifier: GPL-2.0-or-later
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define ORBIS_RTC_ERROR_DATETIME_UNINITIALIZED ((int32_t)0x7FFEF9FE)
#define ORBIS_RTC_ERROR_INVALID_POINTER ((int32_t)0x80B50002)
#define ORBIS_RTC_ERROR_INVALID_VALUE ((int32_t)0x80B50003)
#define ORBIS_RTC_ERROR_BAD_PARSE ((int32_t)0x80B50007)
#define ORBIS_RTC_ERROR_INVALID_YEAR ((int32_t)0x80B50008)
#define ORBIS_RTC_ERROR_INVALID_MONTH ((int32_t)0x80B50009)
#define ORBIS_RTC_ERROR_INVALID_DAY ((int32_t)0x80B5000A)
#define ORBIS_RTC_ERROR_INVALID_HOUR ((int32_t)0x80B5000B)
#define ORBIS_RTC_ERROR_INVALID_MINUTE ((int32_t)0x80B5000C)
#define ORBIS_RTC_ERROR_INVALID_SECOND ((int32_t)0x80B5000D)
#define ORBIS_RTC_ERROR_INVALID_MICROSECOND ((int32_t)0x80B5000E)

#define US_PER_SEC 1000000ULL
#define US_PER_MIN 60000000ULL
#define US_PER_HOUR 3600000000ULL
#define US_PER_DAY 86400000000ULL
#define ORBIS_RTC_UNIX_EPOCH_TICKS 62135596800000000ULL

typedef struct {
    uint64_t tick;
} OrbisRtcTick;

typedef struct {
    uint16_t year;
    uint16_t month;
    uint16_t day;
    uint16_t hour;
    uint16_t minute;
    uint16_t second;
    uint32_t microsecond;
} OrbisRtcDateTime;
_Static_assert(sizeof(OrbisRtcDateTime) == 16, "OrbisRtcDateTime layout");

static int (*check_guest)(uintptr_t, size_t);

void gr2_rtc_configure(int (*check)(uintptr_t, size_t)) {
    check_guest = check;
}

static int valid(const void *pointer, size_t bytes) {
    return check_guest && check_guest((uintptr_t)pointer, bytes);
}

static bool valid_cstr(const char *s, size_t max_len, size_t *out_len) {
    if (!s)
        return false;
    size_t len = 0;
    while (len < max_len) {
        if (!valid(s + len, 1))
            return false;
        if (!s[len])
            break;
        ++len;
    }
    *out_len = len;
    return true;
}

static const char *const k_weekdays[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char *const k_months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                         "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

static bool is_leap(int32_t year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static int32_t days_in_month(int32_t year, int32_t month) {
    static const int8_t days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return month == 2 && is_leap(year) ? 29 : days[month - 1];
}

static uint64_t now_tick(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0)
        return ORBIS_RTC_UNIX_EPOCH_TICKS;
    return (uint64_t)ts.tv_sec * US_PER_SEC + (uint64_t)ts.tv_nsec / 1000 + ORBIS_RTC_UNIX_EPOCH_TICKS;
}

static int64_t tick_unix_seconds(uint64_t tick) {
    return (int64_t)(tick - ORBIS_RTC_UNIX_EPOCH_TICKS) / (int64_t)US_PER_SEC;
}

static int32_t local_offset_minutes(int64_t unix_seconds) {
    const time_t t = (time_t)unix_seconds;
    struct tm date;
    char offset[16] = {0};
    if (!localtime_r(&t, &date) || strftime(offset, sizeof(offset), "%z", &date) != 5 ||
        (offset[0] != '+' && offset[0] != '-'))
        return 0;
    const int hh = (offset[1] - '0') * 10 + (offset[2] - '0');
    const int mm = (offset[3] - '0') * 10 + (offset[4] - '0');
    return (offset[0] == '-' ? -1 : 1) * (hh * 60 + mm);
}

static int32_t rtc_check_valid_local(const OrbisRtcDateTime *t) {
    if (t->year == 0 || t->year > 9999) return ORBIS_RTC_ERROR_INVALID_YEAR;
    if (t->month == 0 || t->month > 12) return ORBIS_RTC_ERROR_INVALID_MONTH;
    if (t->day == 0 || t->day > days_in_month(t->year, t->month)) return ORBIS_RTC_ERROR_INVALID_DAY;
    if (t->hour >= 24) return ORBIS_RTC_ERROR_INVALID_HOUR;
    if (t->minute >= 60) return ORBIS_RTC_ERROR_INVALID_MINUTE;
    if (t->second >= 60) return ORBIS_RTC_ERROR_INVALID_SECOND;
    if (t->microsecond >= 1000000) return ORBIS_RTC_ERROR_INVALID_MICROSECOND;
    return 0;
}

static void rtc_set_tick_local(OrbisRtcDateTime *t, uint64_t tick) {
    uint64_t days = tick / US_PER_DAY + 307;
    uint64_t usec = tick % US_PER_DAY;
    uint32_t j = (uint32_t)((days << 2) - 1);
    uint32_t ly = j / 146097;
    j -= 146097 * ly;
    uint32_t ld = j >> 2;
    j = ((ld << 2) + 3) / 1461;
    ld = (((ld << 2) + 7) - 1461 * j) >> 2;
    uint32_t lm = (5 * ld - 3) / 153;
    ld = (5 * ld + 2 - 153 * lm) / 5;
    ly = 100 * ly + j;
    if (lm < 10) {
        lm += 3;
    } else {
        lm -= 9;
        ++ly;
    }
    t->year = (uint16_t)ly;
    t->month = (uint16_t)lm;
    t->day = (uint16_t)ld;
    t->hour = (uint16_t)(usec / US_PER_HOUR);
    usec %= US_PER_HOUR;
    t->minute = (uint16_t)(usec / US_PER_MIN);
    usec %= US_PER_MIN;
    t->second = (uint16_t)(usec / US_PER_SEC);
    t->microsecond = (uint32_t)(usec % US_PER_SEC);
}

static int32_t rtc_get_tick_local(const OrbisRtcDateTime *t, uint64_t *out_tick) {
    const int32_t ok = rtc_check_valid_local(t);
    if (ok != 0)
        return ok;
    uint64_t month = t->month;
    uint64_t year = t->year;
    if (month > 2) {
        month -= 3;
    } else {
        month += 9;
        year -= 1;
    }
    const uint64_t c = year / 100;
    const uint64_t ya = year - 100 * c;
    uint64_t days = ((146097 * c) >> 2) + ((1461 * ya) >> 2) + (153 * month + 2) / 5 + t->day;
    days -= 307;
    *out_tick = days * US_PER_DAY + t->hour * US_PER_HOUR + t->minute * US_PER_MIN +
                t->second * US_PER_SEC + t->microsecond;
    return 0;
}

static int32_t rtc_get_current_tick(OrbisRtcTick *out) {
    if (!valid(out, sizeof(*out)))
        return ORBIS_RTC_ERROR_DATETIME_UNINITIALIZED;
    const uint64_t tick = now_tick();
    memcpy(out, &tick, sizeof(tick));
    return 0;
}

static int32_t rtc_get_current_network_tick(OrbisRtcTick *out) {
    if (!valid(out, sizeof(*out)))
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    const uint64_t tick = now_tick();
    memcpy(out, &tick, sizeof(tick));
    return 0;
}

static uint32_t rtc_get_tick_resolution(void) {
    return 1000000;
}

static int32_t rtc_set_tick(OrbisRtcDateTime *time_out, const OrbisRtcTick *tick_in) {
    if (!valid(time_out, sizeof(*time_out)) || !valid(tick_in, sizeof(*tick_in)))
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    OrbisRtcTick src;
    memcpy(&src, tick_in, sizeof(src));
    OrbisRtcDateTime dst;
    rtc_set_tick_local(&dst, src.tick);
    memcpy(time_out, &dst, sizeof(dst));
    return 0;
}

static int32_t rtc_get_tick(const OrbisRtcDateTime *time_in, OrbisRtcTick *tick_out) {
    if (!valid(time_in, sizeof(*time_in)) || !valid(tick_out, sizeof(*tick_out)))
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    OrbisRtcDateTime src;
    memcpy(&src, time_in, sizeof(src));
    uint64_t tick = 0;
    const int32_t rc = rtc_get_tick_local(&src, &tick);
    if (rc != 0)
        return rc;
    memcpy(tick_out, &tick, sizeof(tick));
    return 0;
}

static int32_t rtc_tick_add_ticks(OrbisRtcTick *dst_out, const OrbisRtcTick *src_in, int64_t add) {
    if (!valid(dst_out, sizeof(*dst_out)) || !valid(src_in, sizeof(*src_in)))
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    OrbisRtcTick src;
    memcpy(&src, src_in, sizeof(src));
    const uint64_t result = src.tick + (uint64_t)add;
    memcpy(dst_out, &result, sizeof(result));
    return 0;
}

static int32_t rtc_tick_add_seconds(OrbisRtcTick *dst, const OrbisRtcTick *src, int64_t add) {
    return rtc_tick_add_ticks(dst, src, (int64_t)((uint64_t)add * US_PER_SEC));
}

static int32_t rtc_tick_add_minutes(OrbisRtcTick *dst, const OrbisRtcTick *src, int64_t add) {
    return rtc_tick_add_ticks(dst, src, (int64_t)((uint64_t)add * US_PER_MIN));
}

static int32_t rtc_tick_add_hours(OrbisRtcTick *dst, const OrbisRtcTick *src, int32_t add) {
    return rtc_tick_add_ticks(dst, src, (int64_t)add * (int64_t)US_PER_HOUR);
}

static int32_t rtc_tick_add_days(OrbisRtcTick *dst, const OrbisRtcTick *src, int32_t add) {
    return rtc_tick_add_ticks(dst, src, (int64_t)add * (int64_t)US_PER_DAY);
}

static int32_t rtc_tick_add_months(OrbisRtcTick *dst_out, const OrbisRtcTick *src_in, int32_t add) {
    if (!valid(dst_out, sizeof(*dst_out)) || !valid(src_in, sizeof(*src_in)))
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    OrbisRtcTick src;
    memcpy(&src, src_in, sizeof(src));
    if (add == 0) {
        memcpy(dst_out, &src, sizeof(src));
        return 0;
    }
    OrbisRtcDateTime t;
    rtc_set_tick_local(&t, src.tick);
    const int64_t s = add >= 0 ? 1 : -1;
    int64_t year = (int64_t)t.year + add / 12;
    int64_t month0 = (int64_t)t.month + add % 12 - 1;
    if (month0 > 11 || month0 < 0) {
        month0 -= s * 12;
        year += s;
    }
    if (year < 1 || year > 9999)
        return ORBIS_RTC_ERROR_INVALID_YEAR;
    t.year = (uint16_t)year;
    t.month = (uint16_t)(month0 + 1);
    const int32_t last = days_in_month(t.year, t.month);
    if (t.day > last)
        t.day = (uint16_t)last;
    uint64_t out_tick = 0;
    const int32_t rc = rtc_get_tick_local(&t, &out_tick);
    if (rc != 0)
        return rc;
    memcpy(dst_out, &out_tick, sizeof(out_tick));
    return 0;
}

static int32_t rtc_tick_add_years(OrbisRtcTick *dst_out, const OrbisRtcTick *src_in, int32_t add) {
    if (!valid(dst_out, sizeof(*dst_out)) || !valid(src_in, sizeof(*src_in)))
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    OrbisRtcTick src;
    memcpy(&src, src_in, sizeof(src));
    if (add == 0) {
        memcpy(dst_out, &src, sizeof(src));
        return 0;
    }
    OrbisRtcDateTime t;
    rtc_set_tick_local(&t, src.tick);
    const int64_t year = (int64_t)t.year + add;
    if (year < 1 || year > 9999)
        return ORBIS_RTC_ERROR_INVALID_YEAR;
    t.year = (uint16_t)year;
    uint64_t out_tick = 0;
    const int32_t rc = rtc_get_tick_local(&t, &out_tick);
    if (rc != 0)
        return rc;
    memcpy(dst_out, &out_tick, sizeof(out_tick));
    return 0;
}

static int32_t rtc_convert_utc_to_local(const OrbisRtcTick *utc_in, OrbisRtcTick *local_out) {
    if (!valid(utc_in, sizeof(*utc_in)) || !valid(local_out, sizeof(*local_out)))
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    OrbisRtcTick utc;
    memcpy(&utc, utc_in, sizeof(utc));
    const int32_t offset = local_offset_minutes(tick_unix_seconds(utc.tick));
    const uint64_t result = utc.tick + (uint64_t)((int64_t)offset * (int64_t)US_PER_MIN);
    memcpy(local_out, &result, sizeof(result));
    return 0;
}

static int32_t rtc_convert_local_to_utc(const OrbisRtcTick *local_in, OrbisRtcTick *utc_out) {
    if (!valid(local_in, sizeof(*local_in)) || !valid(utc_out, sizeof(*utc_out)))
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    OrbisRtcTick local_t;
    memcpy(&local_t, local_in, sizeof(local_t));
    const int64_t local_sec = tick_unix_seconds(local_t.tick);
    const int32_t guess = local_offset_minutes(local_sec);
    const int32_t offset = local_offset_minutes(local_sec - (int64_t)guess * 60);
    const uint64_t result = local_t.tick + (uint64_t)(-(int64_t)offset * (int64_t)US_PER_MIN);
    memcpy(utc_out, &result, sizeof(result));
    return 0;
}

static int32_t day_of_week_local(int32_t year, int32_t month, int32_t day) {
    static const int8_t t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    const int64_t y = month < 3 ? (int64_t)year - 1 : year;
    return (int32_t)((y + y / 4 - y / 100 + y / 400 + t[month - 1] + day) % 7);
}

static void format_zone(char *out, size_t size, int32_t minutes, bool rfc3339) {
    if (minutes == 0) {
        snprintf(out, size, "%s", rfc3339 ? "Z" : "+0000");
        return;
    }
    const char sign = minutes < 0 ? '-' : '+';
    const int32_t m = minutes < 0 ? -minutes : minutes;
    snprintf(out, size, rfc3339 ? "%c%02d:%02d" : "%c%02d%02d", sign, m / 60 % 100, m % 60);
}

static int32_t rtc_format_rfc2822(char *out, const OrbisRtcTick *tick_utc, int32_t tz_minutes) {
    if (!out)
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    uint64_t base = 0;
    if (tick_utc) {
        if (!valid(tick_utc, sizeof(*tick_utc)))
            return ORBIS_RTC_ERROR_INVALID_POINTER;
        memcpy(&base, tick_utc, sizeof(base));
    } else {
        base = now_tick();
    }
    const uint64_t tick = base + (uint64_t)((int64_t)tz_minutes * (int64_t)US_PER_MIN);
    OrbisRtcDateTime t;
    rtc_set_tick_local(&t, tick);
    if (rtc_check_valid_local(&t) != 0)
        return 0;
    char zone[8];
    format_zone(zone, sizeof(zone), tz_minutes, false);
    const int32_t wday = day_of_week_local(t.year, t.month, t.day);
    char buf[48];
    const int n = snprintf(buf, sizeof(buf), "%s, %02u %s %04u %02u:%02u:%02u %s",
                           k_weekdays[wday], t.day, k_months[t.month - 1],
                           t.year, t.hour, t.minute, t.second, zone);
    if (n < 0 || !valid(out, (size_t)n + 1))
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    memcpy(out, buf, (size_t)n + 1);
    return 0;
}

static int32_t rtc_format_rfc2822_local(char *out, const OrbisRtcTick *tick_utc) {
    uint64_t tick = 0;
    if (tick_utc) {
        if (!valid(tick_utc, sizeof(*tick_utc)))
            return ORBIS_RTC_ERROR_INVALID_POINTER;
        memcpy(&tick, tick_utc, sizeof(tick));
    } else {
        tick = now_tick();
    }
    return rtc_format_rfc2822(out, tick_utc, local_offset_minutes(tick_unix_seconds(tick)));
}

static int32_t rtc_format_rfc3339(char *out, const OrbisRtcTick *tick_utc, int32_t tz_minutes) {
    if (!out)
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    uint64_t base = 0;
    if (tick_utc) {
        if (!valid(tick_utc, sizeof(*tick_utc)))
            return ORBIS_RTC_ERROR_INVALID_POINTER;
        memcpy(&base, tick_utc, sizeof(base));
    } else {
        base = now_tick();
    }
    const uint64_t tick = base + (uint64_t)((int64_t)tz_minutes * (int64_t)US_PER_MIN);
    OrbisRtcDateTime t;
    rtc_set_tick_local(&t, tick);
    char zone[8];
    format_zone(zone, sizeof(zone), tz_minutes, true);
    char buf[48];
    const int n = snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02u.%02u%s",
                           t.year, t.month, t.day, t.hour, t.minute, t.second,
                           t.microsecond / 10000, zone);
    if (n < 0 || !valid(out, (size_t)n + 1))
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    memcpy(out, buf, (size_t)n + 1);
    return 0;
}

static int32_t rtc_get_time_t(const OrbisRtcDateTime *time_in, int64_t *out_time) {
    if (!valid(time_in, sizeof(*time_in)) || !valid(out_time, sizeof(*out_time)))
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    OrbisRtcDateTime src;
    memcpy(&src, time_in, sizeof(src));
    uint64_t tick = 0;
    const int32_t rc = rtc_get_tick_local(&src, &tick);
    if (rc != 0)
        return rc;
    const int64_t sec = tick < ORBIS_RTC_UNIX_EPOCH_TICKS
        ? 0
        : (int64_t)((tick - ORBIS_RTC_UNIX_EPOCH_TICKS) / US_PER_SEC);
    memcpy(out_time, &sec, sizeof(sec));
    return 0;
}

static bool read_digits(const char *s, size_t len, size_t pos, size_t n, int32_t *out) {
    if (pos + n > len)
        return false;
    int32_t v = 0;
    for (size_t i = 0; i < n; ++i) {
        const char c = s[pos + i];
        if (c == ' ' && i == 0 && n > 1)
            continue;
        if (c < '0' || c > '9')
            return false;
        v = v * 10 + (c - '0');
    }
    *out = v;
    return true;
}

static int32_t month_from_name(const char *s, size_t len, size_t pos) {
    if (pos + 3 > len)
        return 0;
    for (int32_t i = 0; i < 12; ++i) {
        if (memcmp(s + pos, k_months[i], 3) == 0)
            return i + 1;
    }
    return 0;
}

static int32_t tick_from_fields(OrbisRtcTick *out, int32_t year, int32_t month, int32_t day,
                                int32_t hour, int32_t minute, int32_t second, uint32_t usec) {
    if (year < 0 || year > 0xFFFF || month < 0 || month > 0xFFFF || day < 0 || day > 0xFFFF)
        return ORBIS_RTC_ERROR_BAD_PARSE;
    const OrbisRtcDateTime t = {(uint16_t)year, (uint16_t)month, (uint16_t)day, (uint16_t)hour,
                                (uint16_t)minute, (uint16_t)second, usec};
    uint64_t tick = 0;
    const int32_t rc = rtc_get_tick_local(&t, &tick);
    if (rc != 0)
        return rc;
    memcpy(out, &tick, sizeof(tick));
    return 0;
}

static int32_t parse_rfc3339_local(OrbisRtcTick *out, const char *s, size_t len) {
    int32_t year, month, day, hour, minute, second;
    if (!read_digits(s, len, 0, 4, &year) || s[4] != '-' || !read_digits(s, len, 5, 2, &month) ||
        s[7] != '-' || !read_digits(s, len, 8, 2, &day) ||
        (s[10] != 'T' && s[10] != 't' && s[10] != ' ') ||
        !read_digits(s, len, 11, 2, &hour) || s[13] != ':' || !read_digits(s, len, 14, 2, &minute) ||
        s[16] != ':' || !read_digits(s, len, 17, 2, &second))
        return ORBIS_RTC_ERROR_BAD_PARSE;
    size_t pos = 19;
    uint32_t usec = 0;
    if (pos < len && s[pos] == '.') {
        ++pos;
        uint32_t scale = 100000;
        const size_t start = pos;
        while (pos < len && s[pos] >= '0' && s[pos] <= '9') {
            usec += (uint32_t)(s[pos] - '0') * scale;
            scale /= 10;
            ++pos;
        }
        if (pos == start)
            return ORBIS_RTC_ERROR_BAD_PARSE;
    }
    int64_t offset = 0;
    if (pos < len && (s[pos] == 'Z' || s[pos] == 'z')) {
        offset = 0;
    } else if (pos < len && (s[pos] == '+' || s[pos] == '-')) {
        int32_t oh, om;
        if (!read_digits(s, len, pos + 1, 2, &oh) || s[pos + 3] != ':' ||
            !read_digits(s, len, pos + 4, 2, &om))
            return ORBIS_RTC_ERROR_BAD_PARSE;
        offset = (int64_t)oh * 60 + om;
        if (s[pos] == '-')
            offset = -offset;
    } else {
        return ORBIS_RTC_ERROR_BAD_PARSE;
    }
    OrbisRtcTick parsed;
    const int32_t rc = tick_from_fields(&parsed, year, month, day, hour, minute, second, usec);
    if (rc != 0)
        return rc;
    parsed.tick += (uint64_t)(-offset * (int64_t)US_PER_MIN);
    memcpy(out, &parsed, sizeof(parsed));
    return 0;
}

static int32_t rtc_parse_rfc3339(OrbisRtcTick *out, const char *date_str) {
    size_t len = 0;
    if (!valid(out, sizeof(*out)) || !valid_cstr(date_str, 64, &len))
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    return parse_rfc3339_local(out, date_str, len);
}

static int32_t rtc_parse_date_time(OrbisRtcTick *out, const char *date_str) {
    size_t len = 0;
    if (!valid(out, sizeof(*out)) || !valid_cstr(date_str, 64, &len))
        return ORBIS_RTC_ERROR_INVALID_POINTER;
    if (len < 20)
        return ORBIS_RTC_ERROR_BAD_PARSE;
    const char key = date_str[19];
    if (key == 'Z' || key == '-' || key == '+' || key == '.')
        return parse_rfc3339_local(out, date_str, len);
    int32_t year, day, hour, minute, second;
    if (key == ':') {
        const int32_t month = month_from_name(date_str, len, 8);
        if (!month || !read_digits(date_str, len, 5, 2, &day) ||
            !read_digits(date_str, len, 12, 4, &year) ||
            !read_digits(date_str, len, 17, 2, &hour) ||
            !read_digits(date_str, len, 20, 2, &minute) ||
            !read_digits(date_str, len, 23, 2, &second))
            return ORBIS_RTC_ERROR_BAD_PARSE;
        OrbisRtcTick parsed;
        const int32_t rc = tick_from_fields(&parsed, year, month, day, hour, minute, second, 0);
        if (rc != 0)
            return rc;
        if (len > 26 && (date_str[26] == '+' || date_str[26] == '-')) {
            int32_t oh, om;
            if (!read_digits(date_str, len, 27, 2, &oh) ||
                !read_digits(date_str, len, 29, 2, &om))
                return ORBIS_RTC_ERROR_BAD_PARSE;
            const int64_t offset = (int64_t)oh * 60 + om;
            parsed.tick += (uint64_t)((date_str[26] == '+' ? -offset : offset) * (int64_t)US_PER_MIN);
        }
        memcpy(out, &parsed, sizeof(parsed));
        return 0;
    }
    const int32_t month = month_from_name(date_str, len, 4);
    if (!month || !read_digits(date_str, len, 8, 2, &day) ||
        !read_digits(date_str, len, 11, 2, &hour) ||
        !read_digits(date_str, len, 14, 2, &minute) ||
        !read_digits(date_str, len, 17, 2, &second) ||
        !read_digits(date_str, len, 20, 4, &year))
        return ORBIS_RTC_ERROR_BAD_PARSE;
    return tick_from_fields(out, year, month, day, hour, minute, second, 0);
}

uintptr_t gr2_rtc_import(const char *module, const char *nid) {
    if (strcmp(module, "libSceRtc") != 0)
        return 0;
    static const struct { const char *nid; uintptr_t address; } bindings[] = {
        {"18B2NS1y9UU", (uintptr_t)rtc_get_current_tick},
        {"zO9UL3qIINQ", (uintptr_t)rtc_get_current_network_tick},
        {"jMNwqYr4R-k", (uintptr_t)rtc_get_tick_resolution},
        {"ueega6v3GUw", (uintptr_t)rtc_set_tick},
        {"8w-H19ip48I", (uintptr_t)rtc_get_tick},
        {"M1TvFst-jrM", (uintptr_t)rtc_convert_utc_to_local},
        {"8Yr143yEnRo", (uintptr_t)rtc_convert_local_to_utc},
        {"07O525HgICs", (uintptr_t)rtc_tick_add_seconds},
        {"mn-tf4QiFzk", (uintptr_t)rtc_tick_add_minutes},
        {"MDc5cd8HfCA", (uintptr_t)rtc_tick_add_hours},
        {"NR1J0N7L2xY", (uintptr_t)rtc_tick_add_days},
        {"CL6y9q-XbuQ", (uintptr_t)rtc_tick_add_months},
        {"-5y2uJ62qS8", (uintptr_t)rtc_tick_add_years},
        {"eiuobaF-hK4", (uintptr_t)rtc_format_rfc2822},
        {"AxHBk3eat04", (uintptr_t)rtc_format_rfc2822_local},
        {"WJ3rqFwymew", (uintptr_t)rtc_format_rfc3339},
        {"BtqmpTRXHgk", (uintptr_t)rtc_get_time_t},
        {"99bMGglFW3I", (uintptr_t)rtc_parse_rfc3339},
        {"NxEI1KByvCI", (uintptr_t)rtc_parse_date_time},
    };
    for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); ++i)
        if (strcmp(nid, bindings[i].nid) == 0)
            return bindings[i].address;
    return 0;
}
