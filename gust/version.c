// An ordinary program: asks Apple's libraries, from the shared cache, which system this is.
#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>

CFDictionaryRef _CFCopySystemVersionDictionary(void);

int main(void)
{
    CFDictionaryRef d = _CFCopySystemVersionDictionary();
    const char *keys[] = {"ProductName", "ProductVersion", "ProductBuildVersion"};
    if (!d) { printf("no system version\n"); return 1; }
    for (int i = 0; i < 3; i++) {
        char text[64] = "?";
        CFStringRef key = CFStringCreateWithCString(NULL, keys[i], kCFStringEncodingUTF8), value = CFDictionaryGetValue(d, key);
        if (value) CFStringGetCString(value, text, sizeof(text), kCFStringEncodingUTF8);
        printf("%s%s", i ? " " : "", text);
        CFRelease(key);
    }
    printf("\n");
    CFRelease(d);
    return 0;
}
