import {readFile, writeFile} from 'node:fs/promises';
import path from 'node:path';

async function patch(root, file, replacements) {
    const target = path.join(root, file);
    let text = (await readFile(target, 'utf8')).replaceAll('\r\n', '\n');
    for (const [before, after] of replacements) {
        if (text.split(before).length !== 2) throw Error(`${file}: preview stage seam changed (${before})`);
        text = text.replace(before, after);
    }
    await writeFile(target, text);
}

const stageReader = `#include <emscripten/emscripten.h>

namespace {
unsigned previewStartStage(unsigned defaultStage, unsigned first, unsigned last) {
    if (defaultStage > last) return defaultStage;
    return EM_ASM_INT({
        const stage = globalThis.__eaglerPreviewStartStage;
        return Number.isInteger(stage) && stage >= $1 && stage <= $2 ? stage : $0;
    }, defaultStage, first, last);
}
}`;

async function patchStart(root, file, originalInclude, replacements) {
    await patch(root, file, [[originalInclude, `${originalInclude}\n${stageReader}`], ...replacements]);
}

async function acceptStageReplay(root, directory) {
    await patch(root, `${directory}/ReplayArchive.cpp`, [[
        'if(info.chapters[0].label!=next.initial_stage())return false;',
        'if(!info.chapterCount||(next.difficulty==4?info.chapters[0].label!=7:info.chapters[info.chapterCount-1].label>6))return false;',
    ]]);
}

export async function patchNativePreviewStages(root, game) {
    const mp = 'web/cpp/multiplayer';
    if (game === 'th08') {
        await patchStart(root, 'web/cpp/game/GameApplication.cpp', '#include "GameApplication.hpp"', [[
            'g.stage=setup.difficulty==4?8:0;',
            'g.stage=session.netplay.Playback()?session.preview_replay_stage:previewStartStage(setup.difficulty==4?8:0,0,7);',
        ]]);
        await patch(root, 'web/cpp/game/GameplaySession.hpp', [[
            'bool replay_legacy_stage_bombs=false;',
            'bool replay_legacy_stage_bombs=false;\n    u32 preview_replay_stage=0;',
        ]]);
        await patch(root, `${mp}/ReplayRuntime.cpp`, [[
            'app.session.replay_legacy_stage_bombs=candidate.Description().legacy_stage_bombs;',
            'app.session.preview_replay_stage=(candidate.Info().chapters[0].label&15)-1;\n    app.session.replay_legacy_stage_bombs=candidate.Description().legacy_stage_bombs;',
        ]]);
    } else if (game === 'th10') {
        await patchStart(root, 'web/cpp/platform/Application.cpp', '#include "Application.hpp"', [[
            'session.difficulty==4?7:1;\n        state.game.reserved_040=',
            'previewStartStage(session.difficulty==4?7:1,1,6);\n        state.game.reserved_040=',
        ]]);
        await patch(root, `${mp}/ReplayArchive.cpp`, [
            ['u32 checkpointCount,u32 frameCount,u32 version){', 'u32 checkpointCount,u32 frameCount,u32 version,u32 initialStage=0){'],
            ['put(out,info.setup.difficulty);put(out,info.setup.difficulty==4?7:1);', 'put(out,info.setup.difficulty);put(out,initialStage?initialStage:info.setup.difficulty==4?7:1);'],
            ['word(p+12)!=(next.setup.difficulty==4?7u:1u))return false;', '(next.setup.difficulty==4?word(p+12)!=7u:word(p+12)<1u||word(p+12)>6u))return false;'],
            ['checkpoint_count_,frameCount,format_version_);', 'checkpoint_count_,frameCount,format_version_,tape_.Info().chapters[0].label&255u);'],
        ]);
        await patch(root, `${mp}/ReplayPlayback.cpp`, [[
            'state.game.stage=direct?i32(selected_stage):setup.difficulty==4?7:1;',
            'state.game.stage=direct?i32(selected_stage):i32(state.multiplayer_replay.Info().chapters[0].label&255u);',
        ]]);
    } else if (game === 'th11') {
        await patchStart(root, 'web/cpp/sdl/Application.cpp', '#include <emscripten.h>', [
            ['if(!stage)stage=replay.Setup().initial_stage();', 'if(!stage)stage=replay.Info().chapters[0].label;'],
            ['opts.stage=stage_override?stage_override:setup.initial_stage();',
                'const auto firstStage=netplay.Playback()?multiplayer_replay.Info().chapters[0].label:previewStartStage(setup.initial_stage(),1,6);\n        opts.stage=stage_override?stage_override:firstStage;'],
        ]);
        await acceptStageReplay(root, mp);
    } else if (game === 'th12') {
        await patchStart(root, 'src/multiplayer/Session.cpp', '#include <ctime>', [[
            'o.stage=s.initial_stage();',
            'o.stage=network.Playback()?playback_.Info().chapters[0].label:previewStartStage(s.initial_stage(),1,6);',
        ]]);
        await acceptStageReplay(root, 'src/multiplayer');
    } else if (game === 'th15') {
        await patchStart(root, 'web/cpp/sdl/BrowserRuntime.cpp', '#include "../multiplayer/InputLanes.hpp"', [
            ['mp_stage=setup.initial_stage();mp_spectator_stage=0;', 'mp_stage=previewStartStage(setup.initial_stage(),1,6);mp_spectator_stage=0;'],
            ['app->mp_options.stage=setup.initial_stage();', 'app->mp_options.stage=mp_stage;'],
            ['app->selected_stage=setup.initial_stage();', 'app->selected_stage=mp_stage;'],
            ['const auto& s=network.Setup();app->practice.enabled=false;', 'const auto& s=network.Setup();\n const auto firstStage=mp_playback?mp_replay.Info().chapters[0].label:previewStartStage(s.initial_stage(),1,6);\n app->practice.enabled=false;'],
            ['s.player_count,s.local_player,s.initial_stage(),s.seed', 's.player_count,s.local_player,firstStage,s.seed'],
            ['mp_stage=s.initial_stage();', 'mp_stage=firstStage;'],
            ['app->selected_stage=s.initial_stage();', 'app->selected_stage=firstStage;'],
        ]);
        await acceptStageReplay(root, mp);
    }
}

export async function patchPackagedPreviewStages(root, game) {
    if (game !== 'th12') return;
    await patch(root, 'multiplayer.mjs', [
        ['export function createMultiplayerRuntime(', `function previewStartStage(options) {
 const stage=globalThis.__eaglerPreviewStartStage;
 if(options.netplayDifficulty===4)return 7;
 return Number.isInteger(stage)&&stage>=1&&stage<=6?stage:1;
}
export function createMultiplayerRuntime(`],
        ['loadStage(options.netplayDifficulty===4?7:1,', 'loadStage(previewStartStage(options),'],
        ['loadStage(getOptions().netplayDifficulty===4?7:1)', 'loadStage(previewStartStage(getOptions()))'],
        ['loadStage(meta.difficulty===4?7:1,', 'loadStage(meta.chapters[0].stage,'],
    ]);
}
