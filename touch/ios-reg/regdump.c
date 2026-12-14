// SPDX-License-Identifier: GPL-3.0-or-later
/* iOS 6(3GS)에서 장치 등록부(IORegistry)의 항목 속성을 XML 로 찍는다. 읽기만 한다. SDK 없이 짓는다(build.sh). */
typedef unsigned int u32;
typedef const void *CF;
extern CF CFDictionaryCreateMutable(CF, long, CF, CF);
extern CF CFPropertyListCreateXMLData(CF, CF);
extern const unsigned char *CFDataGetBytePtr(CF);
extern long CFDataGetLength(CF);
extern u32 IORegistryEntryFromPath(u32, const char *);
extern int IORegistryEntryCreateCFProperties(u32, CF *, CF, u32);
extern CF IOServiceMatching(const char *);
extern u32 IOServiceGetMatchingService(u32, CF);
extern long write(int, const void *, unsigned long);
extern unsigned long strlen(const char *);

static void out(const char *s) { write(1, s, strlen(s)); }

int main(int c, char **v)
{
	for (int i = 1; i < c; i++) {
		u32 e = v[i][0] == '@' ? IOServiceGetMatchingService(0, IOServiceMatching(v[i] + 1)) : IORegistryEntryFromPath(0, v[i]);
		CF d = 0, x;

		out("<!-- "); out(v[i]); out(e ? " -->\n" : " 없음 -->\n");
		if (!e || IORegistryEntryCreateCFProperties(e, &d, 0, 0) || !d)
			continue;
		x = CFPropertyListCreateXMLData(0, d);
		if (x)
			write(1, CFDataGetBytePtr(x), CFDataGetLength(x));
		else
			out("<!-- XML 로 못 바꿈 -->\n");
	}
	return 0;
}
