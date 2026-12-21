/* 纯数学 UTC 字段 -> 本地字段换算（32/64 位共用，不依赖内核 API）。 */
#ifndef HEPU_LOCALTIME_H
#define HEPU_LOCALTIME_H

static inline int hepu_lt_is_leap(int y)
{
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

static inline int hepu_lt_days_in_month(int y, int m)
{
    static const int md[12] = { 31, 28, 31, 30, 31, 30,
                                31, 31, 30, 31, 30, 31 };
    if (m < 1 || m > 12) return 30;
    if (m == 2 && hepu_lt_is_leap(y)) return 29;
    return md[m - 1];
}

static inline int hepu_lt_days_from_2000(int y, int m, int d)
{
    int days = 0;
    if (y >= 2000) {
        for (int yy = 2000; yy < y; yy++)
            days += hepu_lt_is_leap(yy) ? 366 : 365;
    } else {
        for (int yy = y; yy < 2000; yy++)
            days -= hepu_lt_is_leap(yy) ? 366 : 365;
    }
    for (int mm = 1; mm < m; mm++) days += hepu_lt_days_in_month(y, mm);
    return days + d - 1;
}

static inline void hepu_lt_from_utc(int y, int mo, int d,
                                    int h, int mi, int s, int wd,
                                    int offset_min,
                                    int *oy, int *omo, int *od,
                                    int *oh, int *omi, int *os, int *owd)
{
    if (mo < 1) mo = 1;
    if (mo > 12) mo = 12;
    if (d < 1) d = 1;
    {
        int dm = hepu_lt_days_in_month(y, mo);
        if (d > dm) d = dm;
    }
    if (h < 0 || h > 23) h = 0;
    if (mi < 0 || mi > 59) mi = 0;
    if (s < 0 || s > 59) s = 0;
    if (wd < 1 || wd > 7) wd = 1;

    int total_min = h * 60 + mi + offset_min;
    int carry = total_min / 1440;
    int rem = total_min % 1440;
    if (rem < 0) { rem += 1440; carry--; }

    int days = hepu_lt_days_from_2000(y, mo, d) + carry;
    int ly = 2000;
    while (days < 0) { ly--; days += hepu_lt_is_leap(ly) ? 366 : 365; }
    for (;;) {
        int dy = hepu_lt_is_leap(ly) ? 366 : 365;
        if (days < dy) break;
        days -= dy;
        ly++;
    }
    int lm = 1;
    while (days >= hepu_lt_days_in_month(ly, lm)) {
        days -= hepu_lt_days_in_month(ly, lm);
        lm++;
    }
    int ld = days + 1;
    int lwd = ((wd - 1 + carry) % 7 + 7) % 7 + 1;

    if (oy) *oy = ly;
    if (omo) *omo = lm;
    if (od) *od = ld;
    if (oh) *oh = rem / 60;
    if (omi) *omi = rem % 60;
    if (os) *os = s;
    if (owd) *owd = lwd;
}

#endif /* HEPU_LOCALTIME_H */