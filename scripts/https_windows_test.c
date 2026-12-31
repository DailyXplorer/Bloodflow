#include <libavformat/avformat.h>
#include <stdio.h>
#include <string.h>

static int can_read(const char *url) {
    AVIOContext *page = NULL;
    uint8_t text[16];
    int got = avio_open2(&page, url, AVIO_FLAG_READ, NULL, NULL);
    if (got >= 0) got = avio_read(page, text, sizeof(text));
    avio_closep(&page);
    return got > 0;
}

int main(int count, char **words) {
    if (count != 3) return 2;
    int opened = can_read(words[1]);
    printf("https with a certificate that is %s: %s\n", words[2], opened ? "opened" : "refused");
    return opened == (strcmp(words[2], "trusted") == 0) ? 0 : 1;
}
