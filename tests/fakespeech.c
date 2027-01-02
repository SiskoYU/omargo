/* What Omarchy's speech recognition looks like from outside, see src/hearing.h. The file with
   its model is what it hears, or what goes wrong: "unable", "crash" or "nothing". */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char path[4096], text[4096];

int hear_load(const char *speech, const char *detector) {
    FILE *file = fopen(speech, "r"), *begun;
    (void)detector;
    snprintf(path, sizeof path, "%s.begun", speech);
    if ((begun = fopen(path, "a"))) {
        fputc('+', begun);
        fclose(begun);
    }
    /* It is talkative, and that isn't to come between the answers. */
    puts("loading the model");
    if (!file)
        return 0;
    text[fread(text, 1, sizeof text - 1, file)] = 0;
    fclose(file);
    snprintf(path, sizeof path, "%s.asked", speech);
    return strncmp(text, "unable", 6) != 0;
}

const char *hear_words(const int16_t *sound, int samples, const char *language) {
    FILE *file = fopen(path, "a");
    int most = 0;
    for (int i = 0; i < samples; i++)
        most = sound[i] > most ? sound[i] : most;
    if (file) {
        fprintf(file, "%d %d %s\n", samples, most, language ? language : "any");
        fclose(file);
    }
    if (strncmp(text, "crash", 5) == 0)
        abort();
    return strncmp(text, "nothing", 7) == 0 ? NULL : text;
}
