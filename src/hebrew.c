#include "hconverter.h"
#include "hc_internal.h"
#include <stdio.h>
#include <string.h>


/* hc_abs_heb_time defined in hc_internal.h */

int hc_set_hc_heb_time(heb_time* htime, int hours, int parts, int regas)
{
	htime->hour = hours;
	htime->part = parts;
	htime->rega = regas;
	return hours >= 0 && hours < 24 && parts >= 0 && parts < 1080 && regas >= 0 && regas < 76;
}

int get_hour(heb_time* dt) { return dt->hour; }
int get_parts(heb_time* dt) {return dt->part; }

/*!
\brief Enum of months for easier coding.

We start here with a dummy NULL_MONTH so that Nisan==1. 
*/
typedef enum HEB_MONTH {NULL_MONTH, NISAN, IYAR, SIVAN, TAMUZ, AV, ELUL,
    TISHREI, CHESHVAN, KISLEV, TEVETH, SHVAT, ADAR, ADAR_2} heb_month;


int heb_is_leap_year(const int year)
{
    /* check for leapness of a Hebrew year */
    static const int leap_map[19] = { 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0 };
	return leap_map[year % 19];
}

static int heb_year_length(const int year);

/* Month length when the year's length in days is already known.
   Only Cheshvan and Kislev vary, and the year length states which way: a year
   runs 353/354/355 days, or 383/384/385 when it is a leap year, and the three
   cases are exactly SHORT / NORMAL / FULL. Callers that are walking the months
   of one year compute the length once and pass it here, instead of making
   heb_month_length rediscover it -- which costs two molad computations -- on
   every Cheshvan and Kislev lookup. */
static int heb_month_length_in(const int year, const int month, const int year_len)
{
    if (month < 1 || month > 12 + heb_is_leap_year(year))
        return 0;
    switch (month) {
        case NISAN:
        case SIVAN:
        case AV:
        case TISHREI:
        case SHVAT:
            return 30;

        case TEVETH:
        case IYAR:
        case TAMUZ:
        case ELUL:
        case ADAR_2:
            return 29;

        case ADAR:
            return heb_is_leap_year(year) ? 30 : 29;
        case CHESHVAN:
            return (year_len == 355 || year_len == 385) ? 30 : 29;
        case KISLEV:
            return (year_len == 353 || year_len == 383) ? 29 : 30;
        default:
            // invalid month here
            return 0;
    }
}

static int heb_month_length(const int year, const int month)
{
    if (month < 1 || month > 12 + heb_is_leap_year(year))
        return 0;
    /* Only these two need the year length, so only they pay for it. */
    if (month == CHESHVAN || month == KISLEV)
        return heb_month_length_in(year, month, heb_year_length(year));
    return heb_month_length_in(year, month, 0);
}



static int heb_check_date(const int year, const int month, const int day)
{
	if (year < 1)
		return 0;
	if (month > 13 || (month == 13 && !heb_is_leap_year(year)))
		return 0;
	return day > 0 && day <= heb_month_length(year, month);
}

/* internal add/mult exposed via hc_internal.h for tekufot.c */
void hc_add_heb_time(hc_abs_heb_time *target, const hc_abs_heb_time *to_add);
hc_abs_heb_time hc_mult_heb_time(long days, int hours, int parts, int regas, long times);
void hc_get_molad_tohu(hc_abs_heb_time *out);

static void add_parts(hc_abs_heb_time *target, const hc_abs_heb_time *to_add)
{
    target->abs_date += to_add->abs_date;
    target->hour     += to_add->hour;
    target->part     += to_add->part;
    target->rega     += to_add->rega;

    if (target->rega >= 76)  { target->part += target->rega / 76; target->rega %= 76; }
    else if (target->rega < 0) {
        int b = (-target->rega + 75) / 76; target->part -= b; target->rega += b * 76;
    }
    if (target->part >= 1080) { target->hour += target->part / 1080; target->part %= 1080; }
    else if (target->part < 0) {
        int b = (-target->part + 1079) / 1080; target->hour -= b; target->part += b * 1080;
    }
    while (target->hour >= 24) { target->hour -= 24; target->abs_date++; }
    while (target->hour <   0) { target->hour += 24; target->abs_date--; }
}

/* multiply a duration (days,hours,parts,regas) by times */
static hc_abs_heb_time mult_parts(const long days, const int hours, const int parts, const int regas, const long times)
{
    hc_abs_heb_time ret;
    long D = days  * times;
    long H = hours * times;
    long P = parts * times;
    long R = regas * times;

    P += R / 76; R = R % 76;
    if (R < 0) { long b = (-R + 75) / 76; P -= b; R += b * 76; }

    H += P / 1080; P = P % 1080;
    if (P < 0) { long b = (-P + 1079) / 1080; H -= b; P += b * 1080; }

    D += H / 24; H = H % 24;
    if (H < 0) { D--; H += 24; }

    ret.abs_date = D;
    ret.hour     = (int)H;
    ret.part     = (int)P;
    ret.rega     = (int)R;
    return ret;
}

/* ---------------------------------------------------------------------------
   The molad, in chalakim

   A chelek ("part") is 1/1080 of an hour, so a day holds 24*1080 = 25920 of
   them. Counting everything in chalakim turns the molad into one line of
   integer arithmetic, because the calendar defines it as the first molad plus
   a whole number of mean lunar months:

       molad(year) = BaHaRaD + months_before(year) * mean lunar month

   Both of those are constants, so the moment is a multiply and an add, and
   splitting it back into a day, an hour and a chelek is two divisions by
   constants. Nothing here carries, normalises or loops -- which is the point:
   the molad is the hot path, reached twice for every date converted.
   ------------------------------------------------------------------------- */

#define HEB_CHALAKIM_PER_HOUR 1080
#define HEB_CHALAKIM_PER_DAY  (24 * HEB_CHALAKIM_PER_HOUR)             /* 25920 */

/* The mean lunar month the calendar is defined with: 29d 12h 793p. */
#define HEB_MEAN_MONTH_CHALAKIM \
	(29 * HEB_CHALAKIM_PER_DAY + 12 * HEB_CHALAKIM_PER_HOUR + 793)     /* 765433 */

/* BaHaRaD -- the molad of the first Tishrei, on day 2 at 5 hours and 204
   chalakim, the name spelling out beth (2), hey (5), resh-daleth (204). */
#define HEB_FIRST_MOLAD_CHALAKIM \
	(2 * HEB_CHALAKIM_PER_DAY + 5 * HEB_CHALAKIM_PER_HOUR + 204)       /* 57444 */

/* Whole months from the first molad to the molad of this year's Tishrei.

   A 19-year Metonic cycle holds 235 months: twelve in each of its nineteen
   years, plus a thirteenth in each of its seven leap years. So across the
   yr = year - 1 elapsed years the count is 12*yr, plus one for every elapsed
   leap year. A cycle's leap years are those where 7*year mod 19 falls below
   7, which makes the running count of them exactly floor((7*yr + 1) / 19) --
   a closed form, so neither a table nor a loop is needed. */
static long long heb_months_before(const int year)
{
	int yr = year - 1;

	/* Year 1 is the first Hebrew year, and its Tishrei is BaHaRaD itself.
	   Earlier years are not dates at all -- they are only reachable from an
	   abs_date outside the calendar -- and counting no elapsed months for
	   them is what this did before. */
	if (yr < 0)
		yr = 0;

	return 12LL * yr + (7LL * yr + 1) / 19;
}

/* The molad of this year's Tishrei, as chalakim since the start of absolute
   day 0. */
static long long heb_molad_chalakim(const int year)
{
	return HEB_FIRST_MOLAD_CHALAKIM
	     + HEB_MEAN_MONTH_CHALAKIM * heb_months_before(year);
}

static int compute_abs_molad_rosh_hashana(const int year, hc_abs_heb_time *abs_time)
{
	const long long molad = heb_molad_chalakim(year);

	abs_time->abs_date = (long)(molad / HEB_CHALAKIM_PER_DAY);
	abs_time->hour     = (int)(molad % HEB_CHALAKIM_PER_DAY)
	                         / HEB_CHALAKIM_PER_HOUR;
	abs_time->part     = (int)(molad % HEB_CHALAKIM_PER_HOUR);
	abs_time->rega     = 0;	/* a molad always lands on a whole chelek */
	return 0;
}

/* The three dehiyot, each written as the time of day from which it begins to
   apply, in chalakim into the day. As a threshold each one is a single
   comparison, where testing the hour and then the chalakim takes two. */

/* Molad zaken: the molad falls at or after midday. */
#define HEB_DEHIYAH_ZAKEN      (18 * HEB_CHALAKIM_PER_HOUR)            /* 19440 */
/* GaTaRaD: in a common year, a Tuesday molad at or after 9h 204p. */
#define HEB_DEHIYAH_GATARAD    (9 * HEB_CHALAKIM_PER_HOUR + 204)       /*  9924 */
/* BeTU'TeKaPoT: in a year following a leap year, a Monday molad at or after
   15h 589p. */
#define HEB_DEHIYAH_BETUTAKPOT (15 * HEB_CHALAKIM_PER_HOUR + 589)      /* 16789 */

/* Absolute day of Rosh Hashana: the day the molad falls on, moved later where
   the dehiyot require it. */
static long rosh_hashana_abs_date(const int year)
{
	const long long molad = heb_molad_chalakim(year);

	long day = (long)(molad / HEB_CHALAKIM_PER_DAY);

	/* How far into that day the molad falls, and which weekday it is.
	   abs_date % 7 is Saturday-based, as hc_day_of_week is, because the
	   absolute-date epoch is itself a Shabbat. */
	const int time_of_day = (int)(molad % HEB_CHALAKIM_PER_DAY);
	int dw = (int)(day % 7);

	/* All three dehiyot postpone by the same single day, so they collapse
	   into one 0-or-1 instead of a chain of branches.

	   Within each clause the weekday and time come before the leap-year test
	   on purpose: those are comparisons on values already in hand, while
	   heb_is_leap_year costs a division and a lookup, so short-circuiting
	   reaches it only on the Mondays and Tuesdays that could qualify. */
	const int postponed =
		   time_of_day >= HEB_DEHIYAH_ZAKEN
		|| (dw == TUESDAY && time_of_day >= HEB_DEHIYAH_GATARAD
		    && !heb_is_leap_year(year))
		|| (dw == MONDAY && time_of_day >= HEB_DEHIYAH_BETUTAKPOT
		    && year > 0 && heb_is_leap_year(year - 1));

	day += postponed;
	dw = (dw + postponed) % 7;

	/* Lo AD"U rosh: Rosh Hashana never falls on Sunday, Wednesday or Friday,
	   so any of those moves on by one further day. */
	day += (dw == SUNDAY || dw == WEDNESDAY || dw == FRIDAY);

	return day;
}

/* Days in a Hebrew year: the gap between two consecutive new years. */
static int heb_year_length(const int year)
{
	return (int)(rosh_hashana_abs_date(year + 1) - rosh_hashana_abs_date(year));
}

heb_year_type hc_get_heb_year_type(const int year)
{
	const long year_length = heb_year_length(year);
	heb_year_type t;
	if (year_length < 360)
		t = (heb_year_type)(year_length - 353);
	else
		t = (heb_year_type)(year_length - 383);
	return t;
}

/* convert Hebrew day to absolute */
static long heb_to_abs_date (const int year, const int month, const int day)
{
	// Hebrew months are numbered from Tishrei, which is month 7. This is
	// because and additional month on leap year is inserted in Adar, and it
	// is more convenient to have Adar 12th in order. Thus we start with 7, and
	// then wrap up.
	int mon = 7;

	const long rh = rosh_hashana_abs_date(year);
	long ret = rh - 1;
	int months_in_year = 13 + heb_is_leap_year(year);
	/* Tishrei needs no walk at all, so it does not pay for the year length. */
	const int year_len = (month == mon)
		? 0 : (int)(rosh_hashana_abs_date(year + 1) - rh);
	while ( mon != month ) {
		ret += heb_month_length_in(year, mon, year_len);
		mon = (mon + 1) % months_in_year;
	}
	ret += day;
	return ret;
}

/* Day of the year on which each month ends, for each shape of year.

   Rows are the six possible year lengths: 353/354/355 for a common year and
   383/384/385 for a leap year, indexed by

       shape = leap * 3 + (year_len - (leap ? 383 : 353))

   which works because the excess over the shortest year is exactly how many
   of Cheshvan and Kislev are long. Columns are the month ordinal counted from
   Tishrei, so [p-1] is the last day of the p'th month. A common year has only
   twelve months, so its thirteenth column repeats the twelfth and is never
   chosen, the day of the year never exceeding the twelfth. */
static const short HEB_MONTH_END[6][13] = {
    /* 353 */ { 30, 59, 88, 117, 147, 176, 206, 235, 265, 294, 324, 353, 353 },
    /* 354 */ { 30, 59, 89, 118, 148, 177, 207, 236, 266, 295, 325, 354, 354 },
    /* 355 */ { 30, 60, 90, 119, 149, 178, 208, 237, 267, 296, 326, 355, 355 },
    /* 383 */ { 30, 59, 88, 117, 147, 177, 206, 236, 265, 295, 324, 354, 383 },
    /* 384 */ { 30, 59, 89, 118, 148, 178, 207, 237, 266, 296, 325, 355, 384 },
    /* 385 */ { 30, 60, 90, 119, 149, 179, 208, 238, 267, 297, 326, 356, 385 }
};

static int heb_compute_date(const long abs_date, hc_date *target)
{
    target->calendar_type = HEBREW;

	long int absday = abs_date - 1;
	long rh, rh_next;
	int dy, mh, yr, year_len, leap, e, p;
	const short *end;


	/* First find the current Hebrew year. The loop below only counts upwards,
	   so this estimate must never overshoot.

	   A mean lunar month is 29d 12h 793p, which is 765433 chalakim (a day is
	   25920), so a mean year of 235/19 months is 235*765433/19 chalakim.
	   Inverting that gives the elapsed mean years:

	       absday * 25920 * 19 / (235 * 765433) = absday * 492480 / 179876755

	   Rosh Hashana follows the mean molad to within the two days the dehiyot
	   can add, so this is short of the true year by at most one -- which is
	   what the loop wants. The previous estimate divided by 29.7 instead of
	   the true mean month and truncated the cycle count before scaling, so it
	   undershot by about 41 years and cost ~41 molad computations per call.

	   The +1 aims the estimate at the true year rather than just below it, so
	   both correction loops below normally run no times at all. */
	yr = (int)(((long long)absday * 492480) / 179876755LL) + 1;
	if (yr < 1) yr = 1;

	/* Settle the year, keeping both of its boundaries. Searching in both
	   directions costs nothing when the estimate is already right, and lets
	   rh / rh_next be carried out of the loop: the year start is needed for
	   the day-of-year below and the next year's start gives the year length,
	   so neither has to be computed a second time. The yr > 0 guard keeps an
	   out-of-range abs_date from walking off the bottom. */
	rh = rosh_hashana_abs_date(yr);
	while (yr > 0 && rh > abs_date) {
		yr--;
		rh = rosh_hashana_abs_date(yr);
	}
	rh_next = rosh_hashana_abs_date(yr + 1);
	while (rh_next <= abs_date) {
		yr++;
		rh = rh_next;
		rh_next = rosh_hashana_abs_date(yr + 1);
	}

	/* Ok, seems we got the right year now */
	target->year = yr;
	year_len = (int)(rh_next - rh);
	dy = (int)(abs_date - rh + 1);

	/* count as we go through the year; start with Tishrei and save rewinding the cycle */
	/* Turn the day of the year into a month and a day by looking the year's
	   shape up in HEB_MONTH_END, rather than walking the months one at a
	   time and asking for each one's length.

	   A month averages 29.5 days, so scaling by 2/59 estimates the ordinal to
	   within one in either direction; the two corrections then settle it and
	   normally run no times at all. They must terminate because each row is
	   increasing and ends at year_len, which is as large as dy can get.

	   Only the six real year lengths have a row. Any other value means an
	   abs_date outside the calendar, which the month walk made no promise
	   about either; clamping keeps the lookup inside the table and still
	   answers as before, since such a date leaves dy at or below zero and so
	   stops on the first ordinal. */
	leap = heb_is_leap_year(yr);
	e = year_len - (leap ? 383 : 353);
	if (e < 0)
		e = 0;
	else if (e > 2)
		e = 2;
	end = HEB_MONTH_END[leap * 3 + e];

	p = (2 * dy + 57) / 59;
	if (p < 1)
		p = 1;
	while (p > 1 && end[p - 2] >= dy)
		p--;
	while (p < 13 && end[p - 1] < dy)
		p++;

	if (p > 1)
		dy -= end[p - 2];

	/* Ordinal back to the month numbering, which starts at Nisan: the first
	   six ordinals are Tishrei..Adar (or Adar I), a leap year's seventh is
	   Adar II, and the rest run Nisan..Elul. */
	mh = (p <= 6) ? p + 6
	   : (leap && p == 7) ? 13
	   : p - 6 - leap;

	target->month = mh;
	target->day = dy;
	target->calendar_type = HEBREW;
	return 0;
}

int hc_compute_molad(const int year, const int month, const hc_calendar_type cal_type,
		hc_date *date, heb_time *time)
{
	hc_abs_heb_time molad;
	compute_abs_molad_rosh_hashana(year, &molad);
	{
		/* months past Tishrei: Nisan..Elul account for leap year (7 or 6 months before Nisan) */
		int offset = month > 6 ? month - 7
		                       : month - 1 + (heb_is_leap_year(year) ? 7 : 6);
		hc_abs_heb_time to_add = mult_parts(29, 12, 793, 0, offset);
		add_parts(&molad, &to_add);
	}
	heb_compute_date(molad.abs_date, date);
	if (cal_type != HEBREW)
		hc_convert(date, cal_type);

	hc_set_hc_heb_time(time, molad.hour, molad.part, molad.rega);
	return 0;
}

int hc_compute_molad_rosh_hashana(const int year, const hc_calendar_type cal_type,
		hc_date *date, heb_time *time)
{
	return hc_compute_molad(year, 1, cal_type, date, time);
}

int hc_abs_day_to_gregorian(long abs_day, hc_date *out)
{
	/* Straight to the Gregorian implementation. This used to compute the
	   Hebrew date and then call hc_convert(out, GREGORIAN), which converted
	   that back to the same absolute day before computing the Gregorian date
	   -- three conversions to do one, and the Hebrew leg was by far the
	   dearest of them. */
	return greg_impl->compute_date(abs_day, out);
}

int hc_compute_keviut(const int year, int *rosh_hashana_dow, int *pesach_begin_dow, int *ck, int *leap)
{
	long rosh, pesach;
	if (year < 1)
		return -1;
	rosh = rosh_hashana_abs_date(year);
	if (rosh_hashana_dow != NULL)
		*rosh_hashana_dow = (int)(rosh % 7);
	pesach = heb_to_abs_date(year, 1, 15);
	if (pesach_begin_dow != NULL)
		*pesach_begin_dow = (int)(pesach % 7);
	if (ck != NULL)
		*ck = (int)hc_get_heb_year_type(year);
	if (leap != NULL)
		*leap = heb_is_leap_year(year);
	return 0;
}


/* ── package-internal helpers exposed via hc_internal.h ──────────────────── */

void hc_add_heb_time(hc_abs_heb_time *target, const hc_abs_heb_time *to_add)
{
    add_parts(target, to_add);
}

hc_abs_heb_time hc_mult_heb_time(long days, int hours, int parts, int regas, long times)
{
    return mult_parts(days, hours, parts, regas, times);
}

void hc_get_molad_tohu(hc_abs_heb_time *out)
{
    out->abs_date = 2;
    out->hour     = 5;
    out->part     = 204;
    out->rega     = 0;
}

/* next Hebrew month within target_year (used for fallback to Rosh Chodesh) */
static int heb_next_month(const int target_year, const int month)
{
    const int months_in_year = 12 + heb_is_leap_year(target_year);
    if (month == months_in_year) return 1;   /* last month (Adar/Adar II) → Nisan */
    if (month == 6)              return 7;   /* Elul → Tishrei (unreachable: Elul always 29 days) */
    return month + 1;
}

static int anniversary_impl(const int orig_year, const int orig_month, const int orig_day,
                             const int target_year, const int adar_policy_forward, hc_date *out)
{
    int month = orig_month;

    if (!heb_check_date(orig_year, orig_month, orig_day) || target_year < 1)
        return -1;

    /* Adar mapping */
    if (adar_policy_forward) {
        /* anniversary: non-leap Adar → Adar II in leap target year */
        if (month == ADAR && !heb_is_leap_year(orig_year) && heb_is_leap_year(target_year))
            month = ADAR_2;
        else if (month == ADAR_2 && !heb_is_leap_year(target_year))
            month = ADAR;
    } else {
        /* yahrzeit: non-leap Adar stays Adar I in a leap target year */
        if (month == ADAR_2 && !heb_is_leap_year(target_year))
            month = ADAR;
    }

    /* if the exact day doesn't exist in target year, fall to 1st of next month */
    if (orig_day > heb_month_length(target_year, month)) {
        out->calendar_type = HEBREW;
        out->year  = target_year;
        out->month = heb_next_month(target_year, month);
        out->day   = 1;
    } else {
        out->calendar_type = HEBREW;
        out->year  = target_year;
        out->month = month;
        out->day   = orig_day;
    }
    return 0;
}

int hc_anniversary_for(const int orig_year, const int orig_month, const int orig_day,
                        const int target_year, hc_date *out)
{
    return anniversary_impl(orig_year, orig_month, orig_day, target_year, 1, out);
}

int hc_yahrzeit_for(const int death_year, const int death_month, const int death_day,
                     const int target_year, hc_date *out)
{
    /* Special rule for 30 Cheshvan or 30 Kislev, based on whether that day existed
     * in the year immediately following death (first yahrzeit year):
     * - It existed: observe on the 30th when target has it; else 1st of next month.
     *   Falls through to anniversary_impl which handles this identically.
     * - It did not: always the last day of that month in the target year (29 or 30). */
    if (death_day == 30 && (death_month == CHESHVAN || death_month == KISLEV)) {
        if (!heb_check_date(death_year, death_month, death_day) || target_year < 1)
            return -1;
        if (heb_month_length(death_year + 1, death_month) != 30) {
            out->calendar_type = HEBREW;
            out->year  = target_year;
            out->month = death_month;
            out->day   = heb_month_length(target_year, death_month);
            return 0;
        }
        /* first year had the 30th: fall through to anniversary_impl */
    }
    return anniversary_impl(death_year, death_month, death_day, target_year, 0, out);
}

/* set handles */
static hc_cal_impl hc_heb_impl_s =
{
    heb_to_abs_date,
    heb_compute_date,
	heb_check_date,
	heb_is_leap_year,
	heb_month_length
};

hc_cal_impl *heb_impl = &hc_heb_impl_s;
