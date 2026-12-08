/*
 *  Symbols libsndfile references that mm_solver_minimal_1.0.1 does not export.
 *  A side module whose imports are not all resolved never instantiates at all -
 *  the filter simply never registers - so each has to be defined here, the
 *  approach libape, libjxr and libxcf already take.
 *
 *  Only strnlen is on the decoding path: psf_log_printf calls it for every
 *  "%.*s" while libsndfile logs the header it parses, so it is a real
 *  implementation. The others come from paths the filter never takes, because
 *  it reads through sf_open_virtual and never writes:
 *    - access       psf_open_tmpfile (temporary files)
 *    - ftruncate    psf_ftruncate (write mode)
 *    - gmtime_r     psf_get_date_str (date strings written into headers)
 *    - gettimeofday psf_rand_int32 seeding (unique IDs written into headers)
 *    - strerror     error text for a failed file-system call
 */

#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <sys/types.h>
#include <sys/time.h>

size_t strnlen(const char *s, size_t maxlen)
{
	size_t n = 0;
	while ((n < maxlen) && s[n])
		n++;
	return n;
}

int access(const char *path, int mode)
{
	(void)path; (void)mode;
	errno = ENOENT;
	return -1;
}

int ftruncate(int fd, off_t length)
{
	(void)fd; (void)length;
	errno = EBADF;
	return -1;
}

struct tm *gmtime_r(const time_t *timep, struct tm *result)
{
	(void)timep;
	memset(result, 0, sizeof(*result));
	result->tm_mday = 1;
	result->tm_year = 70;
	return result;
}

int gettimeofday(struct timeval *tv, void *tz)
{
	(void)tz;
	if (tv)
	{
		tv->tv_sec = 0;
		tv->tv_usec = 0;
	}
	return 0;
}

char *strerror(int errnum)
{
	(void)errnum;
	return (char *)"I/O error";
}
