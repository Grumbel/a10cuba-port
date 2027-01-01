/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "debrief.h"

#include "app.h"
#include "app_hooks.h"
#include "mission_goals.h"
#include "replays.h"
#include "text.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

enum { WIDTH = 640, HEIGHT = 400 };
static const float TEXT = 11, SMALL = 9.5f, BIG = 18, ROW = 18;

typedef struct {
    SDL_FRect box;
    enum debrief_action action;
} Button;

typedef struct {
    SDL_Renderer *renderer;
    const char *title;
    const char *theater;
    uint32_t scenario;
    const struct flight_summary *summary;
    struct mission_goal goals[GOALS_LIMIT];
    int ngoals;
    int result;         /* 1 won, -1 lost, 0 undecided */
    int done, total;
    bool pad;
    float mouse_x, mouse_y;
    bool mouse;
    Button buttons[2];
    int nbuttons;
    bool running;
    enum debrief_action action;
} Debrief;

static void color(SDL_Renderer *r, int red, int green, int blue)
{
    SDL_SetRenderDrawColor(r, (Uint8)red, (Uint8)green, (Uint8)blue, 255);
}

static bool under_mouse(const Debrief *d, const SDL_FRect *box)
{
    SDL_FPoint at = {d->mouse_x, d->mouse_y};
    return d->mouse && SDL_PointInRectFloat(&at, box);
}

static void push_button(Debrief *d, float x, float w, const char *label,
                        enum debrief_action action)
{
    SDL_FRect box = {x, 336, w, 22};
    bool hot = under_mouse(d, &box);
    color(d->renderer, hot ? 90 : 62, hot ? 94 : 66, hot ? 90 : 62);
    SDL_RenderFillRect(d->renderer, &box);
    color(d->renderer, hot ? 90 : 130, hot ? 200 : 134, hot ? 90 : 130);
    SDL_RenderRect(d->renderer, &box);
    color(d->renderer, 240, 240, 240);
    text_draw(d->renderer, x + (w - text_width(TEXT, FONT_PLAIN, label)) / 2, 347,
              TEXT, FONT_PLAIN, label);
    if (d->nbuttons < 2) d->buttons[d->nbuttons++] = (Button){box, action};
}

static void rule(SDL_Renderer *r, float x0, float x1, float y)
{
    color(r, 70, 76, 70);
    SDL_RenderLine(r, x0, y, x1, y);
}

static void draw_goal_row(SDL_Renderer *r, float left, float right, float y,
                          const struct mission_goal *g, int result)
{
    char count[48];
    if (g->kind == GOAL_LIMIT) {
        if (g->needed > 0) snprintf(count, sizeof count, "%d of %d", g->done, g->needed);
        else snprintf(count, sizeof count, "%d", g->done);
        bool hit = g->needed > 0 && g->done >= g->needed;
        color(r, hit ? 255 : g->done > 0 ? 240 : 170,
              hit ? 110 : g->done > 0 ? 200 : 175,
              hit ? 100 : g->done > 0 ? 100 : 170);
        text_draw(r, left, y, TEXT, FONT_PLAIN, g->name);
        text_draw(r, right - text_width(TEXT, FONT_PLAIN, count), y, TEXT, FONT_PLAIN, count);
        return;
    }

    bool met = mission_goal_done(g) || result > 0;
    const char *status = met ? "done" : "incomplete";
    snprintf(count, sizeof count, "%d of %d", g->done, g->needed);

    if (met) color(r, 110, 225, 110);
    else color(r, 200, 206, 200);
    text_draw(r, left, y, TEXT, FONT_PLAIN, g->name);

    float sx = right - text_width(SMALL, FONT_PLAIN, status);
    float cx = right - 78 - text_width(TEXT, FONT_PLAIN, count);
    if (g->kind == GOAL_EITHER) {
        const char *tag = "(one enough)";
        float tx = cx - 10 - text_width(SMALL, FONT_PLAIN, tag);
        color(r, 140, 146, 140);
        text_draw(r, tx, y, SMALL, FONT_PLAIN, tag);
    }
    color(r, met ? 110 : 210, met ? 225 : 214, met ? 110 : 210);
    text_draw(r, cx, y, TEXT, FONT_PLAIN, count);
    color(r, met ? 90 : 150, met ? 225 : 154, met ? 90 : 150);
    text_draw(r, sx, y, SMALL, FONT_PLAIN, status);
}

static void draw(Debrief *d)
{
    SDL_Renderer *r = d->renderer;
    const SDL_FRect panel = {80, 26, 480, 294};
    const float left = panel.x + 18, right = panel.x + panel.w - 18;
    d->nbuttons = 0;

    color(r, 48, 52, 48);
    SDL_RenderClear(r);

    color(r, 210, 214, 210);
    text_draw(r, panel.x, panel.y - 8, TEXT, FONT_BOLD, "Debriefing");
    color(r, 0, 0, 0);
    SDL_RenderFillRect(r, &panel);
    color(r, 110, 114, 110);
    SDL_RenderRect(r, &panel);

    /* Mission title and flight time. */
    char header[96], elapsed[24], time_line[48];
    if (d->theater && *d->theater) {
        const char *label = !strcmp(d->theater, "germany") ? "Germany"
                          : !strcmp(d->theater, "redflag") ? "Red Flag"
                          : !strcmp(d->theater, "quickstart") ? "Quick Start"
                          : d->theater;
        snprintf(header, sizeof header, "%s: %s", label, d->title ? d->title : "");
    } else {
        snprintf(header, sizeof header, "%s", d->title ? d->title : "Mission");
    }
    color(r, 225, 228, 225);
    text_draw(r, left, panel.y + 18, TEXT, FONT_BOLD, header);

    if (d->summary->steps > 0) {
        replay_time(d->summary->steps, elapsed, sizeof elapsed);
        snprintf(time_line, sizeof time_line, "Flight time: %s", elapsed);
    } else {
        snprintf(time_line, sizeof time_line, "Flight time: --");
    }
    color(r, 160, 170, 160);
    text_draw(r, right - text_width(SMALL, FONT_PLAIN, time_line), panel.y + 18,
              SMALL, FONT_PLAIN, time_line);

    rule(r, left, right, panel.y + 34);

    /* Outcome banner. */
    const char *outcome = d->result > 0 ? "Mission won"
                        : d->result < 0 ? "Mission lost"
                        : d->total > 0 ? "Mission incomplete"
                        : "Mission ended";
    if (d->result > 0) color(r, 90, 235, 90);
    else if (d->result < 0) color(r, 255, 110, 100);
    else if (d->total > 0) color(r, 240, 200, 100);
    else color(r, 210, 214, 210);
    text_draw(r, (WIDTH - text_width(BIG, FONT_BOLD, outcome)) / 2, panel.y + 62,
              BIG, FONT_BOLD, outcome);

    char sub[80];
    if (d->total > 0) {
        snprintf(sub, sizeof sub, "%d of %d %s accomplished",
                 d->done, d->total, d->total == 1 ? "goal" : "goals");
    } else if (d->summary->has_report) {
        snprintf(sub, sizeof sub, "This mission has no tracked goals.");
    } else {
        snprintf(sub, sizeof sub, "No goal data was recorded for this flight.");
    }
    color(r, 175, 182, 175);
    text_draw(r, (WIDTH - text_width(TEXT, FONT_PLAIN, sub)) / 2, panel.y + 88,
              TEXT, FONT_PLAIN, sub);

    rule(r, left, right, panel.y + 106);

    float y = panel.y + 124;
    if (d->ngoals > 0) {
        bool has_limit = false;
        color(r, 150, 160, 150);
        text_draw(r, left, y, SMALL, FONT_BOLD, "Goals");
        text_draw(r, right - text_width(SMALL, FONT_BOLD, "Status"), y, SMALL, FONT_BOLD, "Status");
        y += ROW;
        for (int i = 0; i < d->ngoals; ++i) {
            if (d->goals[i].kind == GOAL_LIMIT) {
                has_limit = true;
                continue;
            }
            draw_goal_row(r, left, right, y, &d->goals[i], d->result);
            y += ROW;
        }
        if (has_limit) {
            y += 6;
            rule(r, left, right, y - 4);
            y += 8;
            color(r, 150, 160, 150);
            text_draw(r, left, y, SMALL, FONT_BOLD, "Loss conditions");
            y += ROW;
            for (int i = 0; i < d->ngoals; ++i) {
                if (d->goals[i].kind != GOAL_LIMIT) continue;
                draw_goal_row(r, left, right, y, &d->goals[i], d->result);
                y += ROW;
            }
        }
    } else {
        const char *win = NULL, *lose = NULL;
        if (mission_goals_describe(d->scenario, &win, &lose) && win) {
            char desc[256];
            if (lose) snprintf(desc, sizeof desc, "To win: %s\nLost if: %s", win, lose);
            else snprintf(desc, sizeof desc, "To win: %s", win);
            color(r, 170, 195, 170);
            text_wrap(r, desc, left, y, right - left, TEXT, 15, 0, 8);
        }
    }

    push_button(d, panel.x, 230, "Fly again", DEBRIEF_RETRY);
    push_button(d, panel.x + 250, 230, "Continue", DEBRIEF_CONTINUE);

    color(r, 150, 154, 150);
    text_draw(r, 10, 370, SMALL, FONT_PLAIN,
              d->pad ? "A / B: continue   X: fly again   Start: menu"
                     : "Enter / Esc: continue   R: fly again   Alt+M: menu");
}

static void handle(Debrief *d, SDL_Event *e)
{
    SDL_ConvertEventToRenderCoordinates(d->renderer, e);
    switch (e->type) {
    case SDL_EVENT_QUIT:
        d->action = DEBRIEF_QUIT;
        d->running = false;
        break;
    case SDL_EVENT_KEY_DOWN:
        d->pad = false;
        switch (e->key.key) {
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
        case SDLK_SPACE:
        case SDLK_ESCAPE:
            d->action = DEBRIEF_CONTINUE;
            d->running = false;
            break;
        case SDLK_R:
            d->action = DEBRIEF_RETRY;
            d->running = false;
            break;
        default:
            break;
        }
        break;
    case SDL_EVENT_MOUSE_MOTION:
        d->mouse = true;
        d->mouse_x = e->motion.x;
        d->mouse_y = e->motion.y;
        break;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        d->mouse = false;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (e->button.button == SDL_BUTTON_LEFT) {
            SDL_FPoint at = {e->button.x, e->button.y};
            for (int i = 0; i < d->nbuttons; ++i) {
                if (SDL_PointInRectFloat(&at, &d->buttons[i].box)) {
                    d->action = d->buttons[i].action;
                    d->running = false;
                    break;
                }
            }
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        d->pad = true;
        d->mouse = false;
        switch (e->gbutton.button) {
        case SDL_GAMEPAD_BUTTON_SOUTH:
        case SDL_GAMEPAD_BUTTON_EAST:
            d->action = DEBRIEF_CONTINUE;
            d->running = false;
            break;
        case SDL_GAMEPAD_BUTTON_WEST:
            d->action = DEBRIEF_RETRY;
            d->running = false;
            break;
        default:
            break;
        }
        break;
    default:
        break;
    }
}

enum debrief_action debrief_run(SDL_Renderer *renderer, const char *title,
                                const char *theater, uint32_t scenario,
                                const struct flight_summary *summary)
{
    Debrief d = {
        .renderer = renderer,
        .title = title,
        .theater = theater,
        .scenario = scenario,
        .summary = summary,
        .running = true,
        .action = DEBRIEF_CONTINUE,
    };
    if (summary->has_report) {
        d.result = (int32_t)summary->report[LIVE_RESULT];
        d.ngoals = mission_goals(summary->report, d.goals);
        d.done = mission_goals_done(d.goals, d.ngoals, &d.total);
        if (d.result > 0) d.done = d.total;
    }
    SDL_ShowCursor();
    while (d.running && app.request == APP_GO_ON) {
        SDL_Event event;
        SDL_SetRenderLogicalPresentation(d.renderer, WIDTH, HEIGHT,
                                         SDL_LOGICAL_PRESENTATION_LETTERBOX);
        while (d.running && app.request == APP_GO_ON && app_hooks.poll(&event)) handle(&d, &event);
        draw(&d);
        app_hooks.present(d.renderer);
    }
    return d.action;
}
