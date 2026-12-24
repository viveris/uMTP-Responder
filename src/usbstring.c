/*
 * uMTP Responder
 * Copyright (c) 2018 - 2026 Viveris Technologies
 *
 * uMTP Responder is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3.0 of the License, or (at your option) any later version.
 *
 * uMTP Responder is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License version 3 for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with uMTP Responder; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

 /**
 * @file   usbstring.c
 * @brief  USB Strings
 * @author Jean-François DEL NERO <Jean-Francois.DELNERO@viveris.fr>
 */

/*
 *
 * Note : This source file is based on the Linux kernel usbstring.c
 * with the following Licence/copyright :
 *
 */

/*
 * Copyright (C) 2003 David Brownell
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published
 * by the Free Software Foundation; either version 2.1 of the License, or
 * (at your option) any later version.
 */

#include "buildconf.h"

#include <inttypes.h>

#include <linux/types.h>
#include <linux/usb/ch9.h>
#include <linux/usb/gadgetfs.h>

#include <errno.h>
#include <string.h>

#include "usbstring.h"

/* From usbstring.[ch] */

static inline void put_unaligned_le16(uint16_t val, uint16_t *cp)
{
	uint8_t *p = (void *)cp;

	*p++ = (uint8_t) val;
	*p++ = (uint8_t) (val >> 8);
}

static int utf8_to_utf16le(const char *s, uint16_t *cp, unsigned len)
{
	int count = 0;
	uint8_t c;
	uint16_t uchar;

	/* this insists on correct encodings, though not minimal ones.
	 * BUT it currently rejects legit 4-byte UTF-8 code points,
	 * which need surrogate pairs.  (Unicode 3.1 can use them.)
	 */
	while (len != 0 && (c = (uint8_t) *s++) != 0) {
		if (c & 0x80) {
			// 2-byte sequence:
			// 00000yyyyyxxxxxx = 110yyyyy 10xxxxxx
			if ((c & 0xe0) == 0xc0) {
				uchar = (c & 0x1f) << 6;

				c = (uint8_t) *s++;
				if ((c & 0xc0) != 0x80)
					goto fail;
				c &= 0x3f;
				uchar |= c;

			// 3-byte sequence (most CJKV characters):
			// zzzzyyyyyyxxxxxx = 1110zzzz 10yyyyyy 10xxxxxx
			} else if ((c & 0xf0) == 0xe0) {
				uchar = (c & 0x0f) << 12;

				c = (uint8_t) *s++;
				if ((c & 0xc0) != 0x80)
					goto fail;
				c &= 0x3f;
				uchar |= c << 6;

				c = (uint8_t) *s++;
				if ((c & 0xc0) != 0x80)
					goto fail;
				c &= 0x3f;
				uchar |= c;

				/* no bogus surrogates */
				if (0xd800 <= uchar && uchar <= 0xdfff)
					goto fail;

			// 4-byte sequence (surrogate pairs, currently rare):
			// 11101110wwwwzzzzyy + 110111yyyyxxxxxx
			//     = 11110uuu 10uuzzzz 10yyyyyy 10xxxxxx
			// (uuuuu = wwww + 1)
			// FIXME accept the surrogate code points (only)

			} else
				goto fail;
		} else
			uchar = c;
		put_unaligned_le16 (uchar, cp++);
		count++;
		len--;
	}
	return count;
fail:
	return -1;
}

int usb_gadget_get_string (struct usb_gadget_strings *table, int id, uint8_t *buf)
{
	struct usb_string *s;
	int len;

	/* descriptor 0 has the language id */
	if (id == 0) {
		buf [0] = 4;
		buf [1] = USB_DT_STRING;
		buf [2] = (uint8_t) table->language;
		buf [3] = (uint8_t) (table->language >> 8);
		return 4;
	}
	for (s = table->strings; s && s->str; s++)
		if (s->id == id)
			break;

	/* unrecognized: stall. */
	if (!s || !s->str)
		return -EINVAL;

	/* string descriptors have length, tag, then UTF16-LE text */
	len = strlen (s->str);
	if (len > 126)
		len = 126;
	memset (buf + 2, 0, 2 * len); /* zero all the bytes */
	len = utf8_to_utf16le(s->str, (uint16_t *)&buf[2], len);
	if (len < 0)
		return -EINVAL;
	buf [0] = (len + 1) * 2;
	buf [1] = USB_DT_STRING;
	return buf [0];
}

int utf8_encode(char *out, uint32_t unicode)
{
	if (unicode <= 0x7F)
	{
		// ASCII
		*out++ = (char) unicode;
		*out++ = 0;
		return 1;
	}
	else if (unicode <= 0x07FF)
	{
		// 2-bytes unicode
		*out++ = (char) (((unicode >> 6) & 0x1F) | 0xC0);
		*out++ = (char) (((unicode >> 0) & 0x3F) | 0x80);
		*out++ = 0;
		return 2;
	}
	else if (unicode <= 0xFFFF)
	{
		// 3-bytes unicode
		*out++ = (char) (((unicode >> 12) & 0x0F) | 0xE0);
		*out++ = (char) (((unicode >>  6) & 0x3F) | 0x80);
		*out++ = (char) (((unicode >>  0) & 0x3F) | 0x80);
		*out++ = 0;
		return 3;
	}
	else if (unicode <= 0x10FFFF)
	{
		// 4-bytes unicode
		*out++ = (char) (((unicode >> 18) & 0x07) | 0xF0);
		*out++ = (char) (((unicode >> 12) & 0x3F) | 0x80);
		*out++ = (char) (((unicode >>  6) & 0x3F) | 0x80);
		*out++ = (char) (((unicode >>  0) & 0x3F) | 0x80);
		*out++ = 0;

		return 4;
	}
	else
	{
		// error
		return 0;
	}
}

int unicode2charstring(char * str, uint16_t * unicodestr, int maxstrsize)
{
	int i,j,ret;
	int chunksize;
	uint32_t unicode,low;
	char tmpstr[8];
	unsigned char * byte_access;

	// Use bytes accesses instead of half word accesses to support unaligned addresses on pre ARMv7 CPUs.
	byte_access = (unsigned char *)unicodestr;

	ret = 0;
	i = 0;
	while( byte_access[0] || byte_access[1] )
	{
		unicode = ( ((uint32_t)byte_access[1]) << 8 ) | byte_access[0];
		byte_access += 2;

		if( unicode >= 0xD800 && unicode <= 0xDFFF )
		{
			// UTF-16 surrogate pair ?
			low = ( ((uint32_t)byte_access[1]) << 8 ) | byte_access[0];
			if( unicode <= 0xDBFF && low >= 0xDC00 && low <= 0xDFFF )
			{
				unicode = 0x10000 + ( (unicode - 0xD800) << 10 ) + (low - 0xDC00);
				byte_access += 2;
			}
			else
				unicode = '?'; // Isolated surrogate
		}

		chunksize = utf8_encode( (char*)&tmpstr, unicode );

		if(!chunksize)
		{   // Error -> default character
			tmpstr[0] = '?';
			tmpstr[1] = 0;
			chunksize = 1;
		}

		if( (i + chunksize) < maxstrsize )
		{
			for( j = 0 ; j < chunksize ; j++ )
			{
				str[i] = tmpstr[j];
				i++;
			}
		}
		else
		{
			str[ maxstrsize - 1 ] = 0;
			ret = 1;
			break;
		}
	};

	if( i < maxstrsize )
		str[i] = 0;

	return ret;
}

// Decode an UTF-8 character. ofs is set to its size, or to 0 if it is not valid.
static uint32_t utf2unicode(const unsigned char* pInput, int * ofs)
{
	uint32_t unicode;
	int i,size;

	*ofs = 0;

	if( pInput[0] < 0x80 )
	{
		*ofs = 1;
		return pInput[0];
	}
	else if( (pInput[0] & 0xE0) == 0xC0 )
	{
		size = 2;
		unicode = pInput[0] & 0x1F;
	}
	else if( (pInput[0] & 0xF0) == 0xE0 )
	{
		size = 3;
		unicode = pInput[0] & 0x0F;
	}
	else if( (pInput[0] & 0xF8) == 0xF0 )
	{
		size = 4;
		unicode = pInput[0] & 0x07;
	}
	else
		return 0x0000;

	for( i = 1; i < size; i++ )
	{
		// Also stops on the end of the string.
		if( (pInput[i] & 0xC0) != 0x80 )
			return 0x0000;

		unicode = (unicode << 6) | (pInput[i] & 0x3F);
	}

	if( unicode > 0x10FFFF )
		return 0x0000;

	*ofs = size;

	return unicode;
}

// Convert an UTF-8 string to UTF-16LE. The characters above 0xFFFF use a surrogate pair.
// Returns the number of 16 bits words written, including the end of string, or -1 if the buffer is too small.
int char2unicodestring(char * unicodestr, int index, int maxsize, char * str, int unicodestrsize)
{
	uint32_t unicode;
	uint16_t words[2];
	int i, ofs, len, nbwords;

	if(index < 0 || unicodestrsize <= 0)
		return -1;

	if(unicodestrsize > 255)
		unicodestrsize = 255;

	len = 0;
	do
	{
		unicode = utf2unicode((unsigned char*)str, &ofs);
		str = str + ofs;

		nbwords = 1;
		words[0] = unicode;
		if( unicode > 0xFFFF )
		{
			nbwords = 2;
			words[0] = 0xD800 | ( (unicode - 0x10000) >> 10 );
			words[1] = 0xDC00 | ( (unicode - 0x10000) & 0x3FF );
		}

		// Keep one word for the end of string.
		if( len + nbwords > unicodestrsize - 1 )
		{
			unicode = 0;
			nbwords = 1;
			words[0] = 0;
		}

		if(maxsize < nbwords * 2 || index > maxsize - nbwords * 2)
			return -1;

		for( i = 0; i < nbwords; i++ )
		{
			unicodestr[index++] = words[i] & 0xFF;
			unicodestr[index++] = (words[i] >> 8) & 0xFF;
			len++;
		}
	} while( unicode );

	return len;
}
