/* Capture (core/capture.c, fm1-lab #1): what is played without REC becomes a take afterwards.
 *
 * First the ring alone (capture.h), then the core with its panel worked as a hand would and what the loop
 * plays counted on MIDI out, as tests/looper.c does. Run by tests/run_tests.sh. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../core/internal.h"
#include "../core/h1.h"
#include "../core/capture.h"

static int fails, checks;
#define CHECK(c, what) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, what); } } while (0)

/* ---- the ring alone ---------------------------------------------------------------------------------- */
static int got_on, got_off, bad_order;
static uint32_t last_t, first_on_t;
static int open_n[128];
static void tally(const CapEv *e, void *ctx)
{
    (void)ctx;
    if (e->t < last_t)
        bad_order++;
    last_t = e->t;
    if (e->on) {
        if (!got_on)
            first_on_t = e->t;
        got_on++;
        open_n[e->note]++;
    } else {
        got_off++;
        open_n[e->note]--;
    }
}
static void tally_reset(void)
{
    got_on = got_off = bad_order = 0;
    last_t = first_on_t = 0;
    memset(open_n, 0, sizeof open_n);
}
static int balanced(void)
{
    int n;
    for (n = 0; n < 128; n++)
        if (open_n[n])
            return 0;
    return 1;
}

static void ring_tests(void)
{
    static Cap c;
    uint32_t from = 0;
    int i, notes;

    cap_clear(&c);
    CHECK(!cap_phrase(&c, 100, 0, &from), "an empty ring has no phrase");

    /* two phrases: notes at 0..300, silence, notes from 1000 */
    for (i = 0; i < 4; i++) {
        cap_put(&c, (uint32_t)(i * 100), 60 + i, 1, 100, 1, -1);
        cap_put(&c, (uint32_t)(i * 100 + 50), 60 + i, 0, 0, 1, -1);
    }
    for (i = 0; i < 3; i++) {
        cap_put(&c, (uint32_t)(1000 + i * 100), 70 + i, 1, 90, 2, -1);
        cap_put(&c, (uint32_t)(1000 + i * 100 + 50), 70 + i, 0, 0, 2, -1);
    }
    CHECK(cap_phrase(&c, 400, 0, &from) && from == 1000, "the last phrase starts after the silence");
    CHECK(cap_phrase(&c, 2000, 0, &from) && from == 0, "a silence shorter than the gap: one phrase from the start");
    CHECK(cap_phrase(&c, 400, 1100, &from) && from == 1100, "nothing before 'after' is a phrase");

    tally_reset();
    notes = cap_take(&c, 1000, 2000, -1, 0, tally, 0);
    CHECK(notes == 3 && got_on == 3 && got_off == 3 && balanced(), "the last phrase: three whole notes");
    CHECK(!bad_order && first_on_t == 1000, "in order of time, from the phrase's first note");

    /* a note-off whose note-on came before 'from' is left out; a note still held ends at now */
    cap_clear(&c);
    cap_put(&c, 10, 60, 1, 100, 1, -1);
    cap_put(&c, 30, 61, 1, 100, 1, -1);
    cap_put(&c, 40, 60, 0, 0, 1, -1);           /* 60's on came before from = 20 */
    tally_reset();
    notes = cap_take(&c, 20, 500, 7, 0, tally, 0);
    CHECK(notes == 1 && got_on == 1 && got_off == 1 && balanced(), "a note cut by 'from' is left out, a held one ends");
    CHECK(last_t == 500, "the held note ends at now");

    /* a note-on twice without an off between: the first ends where the second starts */
    cap_clear(&c);
    cap_put(&c, 10, 64, 1, 100, 1, -1);
    cap_put(&c, 20, 64, 1, 100, 1, -1);
    cap_put(&c, 30, 64, 0, 0, 1, -1);
    tally_reset();
    notes = cap_take(&c, 0, 100, -1, 0, tally, 0);
    CHECK(notes == 2 && got_on == 2 && got_off == 2 && balanced(), "on, on, off: two whole notes");

    /* need_pos: notes played with no loop under them are left out */
    cap_clear(&c);
    cap_put(&c, 10, 60, 1, 100, 1, -1);
    cap_put(&c, 20, 60, 0, 0, 1, -1);
    cap_put(&c, 30, 62, 1, 100, 1, 5);
    cap_put(&c, 40, 62, 0, 0, 1, 15);
    tally_reset();
    notes = cap_take(&c, 0, 100, 25, 1, tally, 0);
    CHECK(notes == 1 && got_on == 1 && balanced(), "with need_pos only the note played over a loop");

    /* far more than the ring holds: the newest are kept, every note whole */
    cap_clear(&c);
    for (i = 0; i < 3000; i++)
        cap_put(&c, (uint32_t)i * 10u, 40 + (i >> 1) % 40, !(i & 1), 100, 1, -1);
    tally_reset();
    notes = cap_take(&c, 0, 40000, -1, 0, tally, 0);
    CHECK(notes == CAP_N / 2 && got_on == got_off && balanced() && !bad_order, "an overrun ring: the newest 256 notes, whole");
    printf("capture: the ring, %d checks so far\n", checks);
}

/* ---- the core -------------------------------------------------------------------------------------------- */
static uint64_t smp;
static uint32_t ms;
static int ons, offs, counting;
static uint8_t heard[128];

static void midi(uint8_t status, uint8_t d1, uint8_t d2)
{
    if (!counting)
        return;
    if ((status & 0xF0) == 0x90 && d2) {
        ons++;
        heard[d1 & 127] = 1;
    } else if ((status & 0xF0) == 0x80 || (status & 0xF0) == 0x90)
        offs++;
}

static double now(void) { return (double)smp * 1000.0 / 44100.0; }
static void until(double at_ms)
{
    static int32_t out[512];
    while (now() < at_ms) {
        h1_render(out, 256);
        smp += 256;
        if ((smp / 256) % 3 == 0)
            h1_frame(ms += 17);
    }
}
static void tap(int b) { h1_button(b, 1); until(now() + 30); h1_button(b, 0); until(now() + 30); }
static double bar_ms(void) { return 4.0 * 60000.0 / st.glo[0]; }

static void play(double t0, double len, int n, int key0)   /* n notes evenly through len ms, held a third of each */
{
    int i;
    for (i = 0; i < n; i++) {
        double at = t0 + len * i / n;
        until(at);
        h1_key(key0 + i, 1);
        until(at + len / n / 3.0);
        h1_key(key0 + i, 0);
    }
}

static int count_pass(double len)
{
    double t = now();
    ons = offs = 0;
    memset(heard, 0, sizeof heard);
    counting = 1;
    until(t + len);
    counting = 0;
    return ons;
}

static const char *capture_now(void)             /* capture, and what the screen says */
{
    h1_capture();
    until(now() + 120);
    return h1_toast_now();
}

static void clear_all(void)
{
    if (!h1_loop_quiet())
        tap(H1_BTN_PLAY);
    h1_button(H1_BTN_REC, 1); until(now() + 3300); h1_button(H1_BTN_REC, 0); until(now() + 100);
    h1_button(H1_BTN_REC, 1); until(now() + 60); h1_button(H1_BTN_REC, 0); until(now() + 100);
}

static void core_tests(void)
{
    const char *said;
    double bar, t0;
    int got, layers0, i, k;

    h1_init(44100);
    h1_midi_out(midi);
    until(100);
    bar = bar_ms();

    /* nothing played yet */
    said = capture_now();
    CHECK(!strcmp(said, "NOTHING PLAYED"), "nothing played: the screen says so");
    CHECK(h1_loop_room() == NLEV / 2, "and the loop stays empty");

    /* eight notes over a bar and a half, no REC: a loop of two bars, playing at once */
    t0 = now() + 50;
    play(t0, bar * 1.5, 8, 0);
    until(now() + bar * 0.5);
    said = capture_now();
    CHECK(!strcmp(said, "CAPTURED"), "a phrase captured: the screen says so");
    CHECK(!h1_loop_quiet(), "the captured loop plays at once");
    got = count_pass(bar * 2.0);
    printf("capture: a bar and a half of 8 notes, no REC: %d notes a pass of two bars\n", got);
    CHECK(got == 8, "every captured note plays, once a pass");
    for (i = 0, k = 0; i < 8; i++)
        k += heard[53 + i];                      /* key 0 = F3 = MIDI 53 */
    CHECK(k == 8, "the notes played are the notes captured");
    CHECK(offs >= ons, "every note the loop starts it lets go");

    /* again at once: what was taken is not taken twice */
    said = capture_now();
    CHECK(!strcmp(said, "NOTHING PLAYED"), "a second capture takes nothing twice");
    got = count_pass(bar * 2.0);
    CHECK(got == 8, "and the loop is as it was");

    /* played along with the loop, no REC: captured into the loop where it was heard, a layer of its own */
    layers0 = eng_layer_count();
    h1_encoder(H1_ENC_PRESET, 1);                /* another instrument */
    until(now() + 100);
    t0 = now() + 20;
    play(t0, bar * 2.0 - 100, 4, 14);
    until(t0 + bar * 2.0);
    said = capture_now();
    CHECK(!strcmp(said, "CAPTURED"), "played along: captured");
    CHECK(eng_layer_count() == layers0 + 1, "as a layer of its own");
    said = capture_now();                        /* (at once, the same notes still inside the last pass) */
    CHECK(!strcmp(said, "NOTHING PLAYED"), "captured again at once: nothing played along since");
    got = count_pass(bar * 2.0);
    printf("capture: played along, 4 notes: %d notes a pass\n", got);
    CHECK(got == 12, "the loop's 8 and the 4 played along");
    for (i = 0, k = 0; i < 4; i++)
        k += heard[53 + 14 + i];
    CHECK(k == 4, "the notes played along are the ones heard");

    /* a key held through the capture: its note ends, nothing hangs */
    t0 = now() + 20;
    until(t0);
    h1_key(20, 1);
    until(t0 + bar * 0.5);
    said = capture_now();
    h1_key(20, 0);
    CHECK(!strcmp(said, "CAPTURED"), "a held note is captured");
    got = count_pass(bar * 2.0);
    CHECK(got == 13 && offs >= ons, "and ends: a note-off for every note-on");

    /* a stopped loop, and a take armed: not now */
    tap(H1_BTN_PLAY);
    said = capture_now();
    CHECK(!strcmp(said, "PLAY THE LOOP"), "a stopped loop: play it first");
    tap(H1_BTN_REC);                             /* armed */
    said = capture_now();
    CHECK(!strcmp(said, "CAPTURE: NOT NOW"), "a take armed: not now");
    tap(H1_BTN_REC);                             /* (disarmed) */

    /* REC's own notes are not captured as well */
    clear_all();
    CHECK(h1_loop_room() == NLEV / 2, "cleared");
    st.seq[1] = 1;                               /* BARS 2 */
    tap(H1_BTN_REC);
    t0 = now() + 50;
    play(t0, bar * 2.0, 6, 0);
    until(t0 + bar * 2.0 + 40);                  /* round once: the take closes and plays */
    said = capture_now();
    CHECK(!strcmp(said, "NOTHING PLAYED"), "what REC recorded is not captured again");

    /* two phrases with silence between: only the last */
    clear_all();
    t0 = now() + 50;
    play(t0, bar, 5, 0);
    until(now() + bar * 3.0);                    /* three bars of silence */
    t0 = now();
    play(t0, bar, 3, 10);
    until(now() + 200);
    said = capture_now();
    CHECK(!strcmp(said, "CAPTURED"), "after silence: the last phrase captured");
    got = count_pass(bar);
    printf("capture: two phrases, three bars apart: %d notes a pass of one bar\n", got);
    CHECK(got == 3, "only the last phrase");

    /* the test binding: REC held, then PLAY. Neither does what it does alone */
    clear_all();
    t0 = now() + 50;
    play(t0, bar, 4, 2);
    until(now() + 200);
    h1_button(H1_BTN_REC, 1);
    until(now() + 80);
    h1_button(H1_BTN_PLAY, 1);
    until(now() + 60);
    h1_button(H1_BTN_PLAY, 0);
    until(now() + 60);
    h1_button(H1_BTN_REC, 0);
    until(now() + 150);
    CHECK(!strcmp(h1_toast_now(), "CAPTURED"), "REC held, then PLAY: captured");
    got = count_pass(bar);
    CHECK(got == 4, "the phrase loops");
    CHECK(!eng_loop_taking(), "and REC did not arm or record a take");
    printf("capture: the core, %d checks in all\n", checks);
}

int main(void)
{
    ring_tests();
    core_tests();
    printf("capture: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
