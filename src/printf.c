/*
 *		      hapboot1, based on OpenBLT
 *
 *	@author		Jokubas M.
 *	@file		printf.c
 *	@date		2026 11 28
 *
 *	SPDX-License-Identifier: GPL-3.0-or-later
 *
 * printf() for the console, straight to the UART with no buffer: %d %u %x
 * %X %s %c %%, with a zero or space padded width.
 */

#include <stdarg.h>
#include <boot.h>

#if (BOOT_CONSOLE_UART_ENABLE > 0)

static int put_uint(unsigned int value, unsigned int base, int width,
		    char pad, char letter, char sign)
{
	char digits[10];
	int n = 0;
	int len;

	do {
		unsigned int d = value % base;

		digits[n++] = d < 10 ? '0' + d : letter + d - 10;
		value /= base;
	} while (value);

	len = n;
	if (sign) {
		width--;
		len++;
	}
	// the sign goes before zeros but after spaces
	if (sign && pad == '0') {
		ConsoleSendChar(sign);
	}
	for (; width > n; width--, len++) {
		ConsoleSendChar(pad);
	}
	if (sign && pad != '0') {
		ConsoleSendChar(sign);
	}
	while (n) {
		ConsoleSendChar(digits[--n]);
	}

	return len;
}

int printf(const char *fmt, ...)
{
	va_list ap;
	int len = 0;

	va_start(ap, fmt);

	for (; *fmt; fmt++) {
		char pad = ' ';
		int width = 0;

		if (*fmt != '%') {
			ConsoleSendChar(*fmt);
			len++;
			continue;
		}

		fmt++;
		if (*fmt == '0') {
			pad = '0';
			fmt++;
		}
		while (*fmt >= '0' && *fmt <= '9') {
			width = width * 10 + (*fmt++ - '0');
		}

		switch (*fmt) {
		case 'd': {
			int value = va_arg(ap, int);

			if (value < 0) {
				len += put_uint(0u - (unsigned int)value, 10, width, pad, 'a', '-');
			} else {
				len += put_uint(value, 10, width, pad, 'a', 0);
			}
			break;
		}
		case 'u':
			len += put_uint(va_arg(ap, unsigned int), 10, width, pad, 'a', 0);
			break;
		case 'x':
			len += put_uint(va_arg(ap, unsigned int), 16, width, pad, 'a', 0);
			break;
		case 'X':
			len += put_uint(va_arg(ap, unsigned int), 16, width, pad, 'A', 0);
			break;
		case 's': {
			const char *s = va_arg(ap, const char *);

			while (*s) {
				ConsoleSendChar(*s++);
				len++;
			}
			break;
		}
		case 'c':
			ConsoleSendChar((char)va_arg(ap, int));
			len++;
			break;
		case '\0':
			fmt--;
			break;
		default:
			ConsoleSendChar(*fmt);
			len++;
			break;
		}
	}

	va_end(ap);

	return len;
}

#endif
