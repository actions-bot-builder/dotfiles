(() => {
  'use strict';
  const lib = globalThis.UserScriptLib ??= {};
  const music = lib.music ??= {};
  const css = `
        /* === SOUNDCLOUD COMPACT STYLES === */
        .soundList__item { position: relative !important; }
        .sc-floating-time {
            position: absolute !important; top: 6px !important; left: -150px !important;
            width: 140px !important; text-align: right !important; font-size: 11px !important;
            color: #777 !important; font-family: "Inter", "Lucida Grande", Arial, sans-serif !important;
            font-weight: 600 !important; pointer-events: none !important; white-space: nowrap !important;
            z-index: 10 !important; opacity: 0.8;
        }
        .sc-floating-time .sc-repost-link {
            display: block !important;
            margin-top: 3px !important;
            font-size: 10px !important;
            line-height: 1.2 !important;
            color: #f50 !important;
            font-weight: 600 !important;
            text-decoration: underline !important;
            pointer-events: auto !important;
            white-space: nowrap !important;
            overflow: hidden !important;
            text-overflow: ellipsis !important;
            cursor: pointer !important;
        }
        .sc-floating-time .sc-repost-link:hover { color: #ff7733 !important; }
        .sc-duplicate-track { display: none !important; }
        .soundList__item, .soundList__item *, .sound__waveform, .sound__waveform *, .waveform, .waveform * {
            transition: none !important; animation: none !important;
        }
        .soundContext { display: none !important; }
        .soundList__item, .soundList__item.active, .soundList__item:hover {
            margin: 0 !important; padding: 2px 140px 2px 0 !important; min-height: auto !important;
            border-bottom: 1px solid #222 !important; height: auto !important;
        }

        .sc-classic .playControls__soundBadge { width: 540px !important; }

        .soundList__item .sound,
        .soundList__item .sound.active,
        .soundList__item .sound.playing,
        .soundList__item .sound.visualSound,
        .soundList__item .sound.visualSound.playing,
        .soundList__item .sound.visualSound.active {
            position: relative !important;
            overflow: hidden !important;
            padding: 0 !important;
            margin: 0 !important;
            min-height: 0 !important;
            height: auto !important;
        }
        .soundList__item .sound__body {
            display: flex !important;
            align-items: flex-start !important;
            position: relative !important;
            overflow: hidden !important;
            padding: 0 !important;
            margin: 0 !important;
            min-height: 0 !important;
            height: auto !important;
        }
        .soundList__item .sound__artwork {
            position: relative !important;
            top: auto !important; right: auto !important; bottom: auto !important; left: auto !important;
            flex: 0 0 auto !important;
            width: auto !important;
            height: auto !important;
            margin: 0 10px 0 0 !important;
            padding: 0 !important;
            transform: none !important;
            opacity: 1 !important;
            visibility: visible !important;
            display: block !important;
        }
        .soundList__item .sound__content,
        .soundList__item .visualSound__wrapper {
            flex: 1 1 0% !important;
            min-width: 0 !important;
            position: relative !important;
            top: auto !important; right: auto !important; bottom: auto !important; left: auto !important;
            overflow: hidden !important;
            padding: 0 !important;
            margin: 0 !important;
            min-height: 0 !important;
            height: auto !important;
            transform: none !important;
        }

        .soundList__item .sound.active .sound__waveform,
        .soundList__item .sound.playing .sound__waveform,
        .soundList__item .sound.visualSound .sound__waveform,
        .soundList__item .sound.visualSound.playing .sound__waveform,
        .soundList__item .sound__waveform {
            margin: 0 !important;
            padding: 0 !important;
            height: 60px !important;
            transform: none !important;
            display: block !important;
            visibility: visible !important;
            opacity: 1 !important;
            position: relative !important;
            top: auto !important; right: auto !important; bottom: auto !important; left: auto !important;
            overflow: hidden !important;
        }
        .soundList__item .waveform, .soundList__item .waveform.loaded.playing, .soundList__item .waveform__layer, .soundList__item .waveform__scene {
            height: 60px !important; margin: 0 !important; padding: 0 !important;
            position: relative !important;
        }

        .visualSound__progress,
        .visualSound__progress *,
        .soundList__item .progressBar,
        .soundList__item .progressBar__buffer,
        .soundList__item .progressBar__bar,
        .soundList__item .progressBar__barWrapper {
            display: none !important;
            height: 0 !important;
            width: 0 !important;
            margin: 0 !important;
            padding: 0 !important;
            visibility: hidden !important;
            opacity: 0 !important;
            pointer-events: none !important;
        }

        .commentPopover,
        .commentPopover * {
            pointer-events: none !important;
        }

        .commentForm, .commentForm.visible, .commentForm__transition, .commentForm__wrapper, .commentPlaceholder {
            display: none !important; height: 0 !important; margin: 0 !important; padding: 0 !important;
            visibility: hidden !important; opacity: 0 !important; pointer-events: none !important;
        }
        .soundList__item .sound__header, .soundList__item .sound.playing .sound__header,
        .soundList__item .sound.visualSound .sound__header, .soundList__item .sound.visualSound.playing .sound__header {
            position: relative !important;
            top: auto !important; right: auto !important; bottom: auto !important; left: auto !important;
            margin: 0 0 8px 0 !important; padding: 0 !important; min-height: 0 !important;
            transform: none !important; opacity: 1 !important; visibility: visible !important;
        }
        .soundList__item .sound__footer, .soundList__item .sound.playing .sound__footer,
        .soundList__item .sound.visualSound .sound__footer, .soundList__item .sound.visualSound.playing .sound__footer {
            position: relative !important;
            top: auto !important; right: auto !important; bottom: auto !important; left: auto !important;
            margin: 8px 0 0 0 !important; padding: 0 !important; min-height: 0 !important;
            transform: none !important; opacity: 1 !important; visibility: visible !important;
        }
        .soundList__item .visuals, .soundList__item .visuals__container, .soundList__item .visuals__transition { display: none !important; background-image: none !important; }
        .soundList__item .streamContext { background: transparent !important; }

        .sc-played-track .sound__body { filter: grayscale(100%) opacity(0.3) !important; }
        .sc-blacklisted-track .sound__body { filter: sepia(1) hue-rotate(-50deg) saturate(5) brightness(0.4) !important; }
        .sc-played-subtrack { filter: grayscale(100%) opacity(0.3) !important; }

        .sc-currently-playing .sound__body,
        .soundList__item.sc-currently-playing {
            background-color: rgba(255, 215, 0, 0.22) !important;
            border-radius: 4px;
            filter: none !important;
            opacity: 1 !important;
        }

        body.sc-hide-played .soundList__item.sc-played-track:not(.sc-session-played) { display: none !important; }
        body.sc-hide-blocked .soundList__item.sc-blacklisted-track { display: none !important; }
        .soundList__item.sc-user-blacklisted { display: none !important; }

        .sc-toggle-played-btn, .sc-toggle-blocked-btn, .sp-toggle-hide-btn {
            position: fixed; z-index: 999999; background-color: #111; color: #fff;
            border: 1px solid #333; padding: 6px 12px; border-radius: 4px; font-family: Inter, sans-serif;
            font-size: 11px; font-weight: bold; cursor: pointer; box-shadow: 0 2px 8px rgba(0,0,0,0.5); transition: all 0.2s ease;
        }
        .sc-toggle-played-btn { top: 10px; right: 15px; }
        .sc-toggle-blocked-btn { top: 48px; right: 15px; }
        .sc-toggle-played-btn:hover, .sc-toggle-blocked-btn:hover, .sp-toggle-hide-btn:hover { background-color: #222; border-color: #555; }
        .sc-toggle-played-btn.active { background-color: #f50; border-color: #f50; color: #fff; }
        .sc-toggle-blocked-btn.active { background-color: #e74c3c; border-color: #e74c3c; color: #fff; }

        .sp-toggle-hide-btn { top: 12px; right: 140px; }
        .sp-toggle-hide-btn.active { background-color: #A4E139; border-color: #A4E139; color: #000; }
        body.sp-hide-played .spotify-played-row:not(.spotify-currently-playing) {
            display: none !important;
        }

        .sc-filter-panel {
            position: absolute; top: 0; right: 0; width: 140px; height: 100%; background: #111; border-left: 1px solid #333;
            display: flex; flex-direction: column; padding: 4px; box-sizing: border-box; gap: 2px; z-index: 5; overflow-y: auto;
        }
        .sc-tag-btn {
            font-family: Inter, sans-serif; font-size: 10px; padding: 4px 6px; border: none; cursor: pointer; color: white;
            border-radius: 3px; text-align: left; white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
        }
        .btn-blacklist { background: #0062cc; }
        .btn-unblacklist { background: #ffd900; color: #000; font-weight: bold; }

        /* === SPOTIFY COMPACT & STREAMLINING STYLES === */
        .zd3Ir_sxPGuZ1SBd6hIZ,
        .P91StDUW8iiKx4vRlEpx,
        .P1gonXxOQOMxY_VaRdej,
        .IXx1pH_amQxKy66dbBJl,
        .nYfi82ml4ev3Qj7CaoNi,
        .dbOUwNSA_yoVuTIx2hMf {
            display: none !important;
            height: 0 !important;
            margin: 0 !important;
            padding: 0 !important;
            visibility: hidden !important;
            pointer-events: none !important;
        }

        [role="row"]:has([role="columnheader"]),
        [role="columnheader"],
        [data-scroll-size-invariant-class],
        .N87seVZ8Bw6xEsQPVwsj,
        [data-testid="track-list"] button[aria-label="Change visible columns"] {
            display: none !important;
            height: 0 !important;
            margin: 0 !important;
            padding: 0 !important;
            visibility: hidden !important;
            pointer-events: none !important;
        }

        .Kk1wrqS3hIvjOFLxYHSy,
        .YJ1Fk3MYSr81ZK5aWmlb,
        [data-testid="track-list"] {
            margin: 0 !important;
            padding: 0 !important;
            min-height: 0 !important;
            border: none !important;
        }

        [data-testid="tracklist-row"],
        [data-encore-id="listRow"],
        [role="row"]:has([role="gridcell"]),
        [role="row"],
        [role="gridcell"] {
            border: none !important;
            border-bottom: none !important;
            padding-bottom: 0 !important;
            padding-block-end: 0 !important;
            margin-bottom: 0 !important;
            margin-block-end: 0 !important;
            cursor: pointer !important;
        }

        /* === SPOTIFY SHELF / LATEST RELEASES COMPACT ROW VIEW === */
        [data-shelf="shelf"],
        [data-testid="component-shelf"] {
            --shelf-min-height: 0px !important;
            min-height: 0 !important;
            margin-bottom: 8px !important;
        }

        [data-shelf="shelf"] [data-testid="grid-container"],
        [data-testid="component-shelf"] [data-testid="grid-container"] {
            display: flex !important;
            flex-direction: column !important;
            grid-template-columns: none !important;
            gap: 2px !important;
            margin: 0 !important;
            padding: 0 !important;
            width: 100% !important;
            max-width: 100% !important;
        }

        [data-shelf="shelf"] [data-testid="grid-container"] > div,
        [data-testid="component-shelf"] [data-testid="grid-container"] > div,
        .YZsbtPPoVtHvmOK9tjxW,
        .wOvNlC6lBhqx8yqyROJx,
        .M0AbK62eM3A7CTma9cWy {
            width: 100% !important;
            max-width: 100% !important;
            height: auto !important;
            min-height: 0 !important;
            margin: 0 !important;
            padding: 0 !important;
            display: block !important;
        }

        /* Completely hide full-bleed overlay/backdrop decorations */
        [data-shelf="shelf"] [data-encore-id="box"] > div[aria-hidden="true"],
        [data-shelf="shelf"] [data-encore-id="box"] > .W7ETd1fZHm0MV0Jqtjeu,
        [data-shelf="shelf"] [data-encore-id="box"] > .YvU02CoZ9ouOpZGBv1Fe,
        [data-shelf="shelf"] [data-encore-id="box"] > .B7aJyU64qkdxz8lQJJ22,
        [data-shelf="shelf"] .keNUwdKDTnWUmQJfEntU,
        [data-shelf="shelf"] .lTVJ0ol9E6IKKROvuxdX,
        [data-testid="component-shelf"] [data-encore-id="box"] > div[aria-hidden="true"],
        [data-testid="component-shelf"] [data-encore-id="box"] > .W7ETd1fZHm0MV0Jqtjeu,
        [data-testid="component-shelf"] [data-encore-id="box"] > .YvU02CoZ9ouOpZGBv1Fe,
        [data-testid="component-shelf"] [data-encore-id="box"] > .B7aJyU64qkdxz8lQJJ22,
        [data-testid="component-shelf"] .keNUwdKDTnWUmQJfEntU,
        [data-testid="component-shelf"] .lTVJ0ol9E6IKKROvuxdX {
            display: none !important;
        }

        /* Transform Shelf Card Box into Compact Horizontal Row */
        [data-shelf="shelf"] [data-encore-id="box"],
        [data-testid="component-shelf"] [data-encore-id="box"] {
            display: flex !important;
            flex-direction: row !important;
            align-items: center !important;
            justify-content: space-between !important;
            height: 48px !important;
            min-height: 48px !important;
            max-height: 48px !important;
            padding: 0 14px 0 10px !important;
            margin: 0 !important;
            border-radius: 4px !important;
            border-bottom: 1px solid rgba(255, 255, 255, 0.05) !important;
            background: transparent !important;
            background-color: transparent !important;
            transition: background-color 0.1s ease !important;
            box-sizing: border-box !important;
            position: relative !important;
            overflow: hidden !important;
            cursor: pointer !important;
        }

        [data-shelf="shelf"] [data-encore-id="box"]:hover,
        [data-testid="component-shelf"] [data-encore-id="box"]:hover {
            background-color: hsla(0, 0%, 100%, 0.07) !important;
        }

        /* Header (Artwork + Title + Artists) - Neutralize absolute positioning */
        [data-shelf="shelf"] [data-encore-id="box"] > header,
        [data-testid="component-shelf"] [data-encore-id="box"] > header {
            position: static !important;
            inset: auto !important;
            top: auto !important;
            left: auto !important;
            right: auto !important;
            bottom: auto !important;
            display: flex !important;
            flex-direction: row !important;
            align-items: center !important;
            flex: 1 1 auto !important;
            min-width: 0 !important;
            width: auto !important;
            height: 100% !important;
            margin: 0 !important;
            padding: 0 !important;
            background: transparent !important;
            opacity: 1 !important;
            visibility: visible !important;
            pointer-events: auto !important;
            overflow: hidden !important;
        }

        /* Artwork Thumbnail container */
        [data-shelf="shelf"] [data-encore-id="box"] .KUCHf8a9HcsIPEzlTcdT,
        [data-shelf="shelf"] [data-encore-id="box"] .Xiae2jn2eol8jyVewKUD,
        [data-shelf="shelf"] [data-encore-id="box"] .Xiae2jn2eol8jyVewKUD > div,
        [data-testid="component-shelf"] [data-encore-id="box"] .KUCHf8a9HcsIPEzlTcdT,
        [data-testid="component-shelf"] [data-encore-id="box"] .Xiae2jn2eol8jyVewKUD,
        [data-testid="component-shelf"] [data-encore-id="box"] .Xiae2jn2eol8jyVewKUD > div {
            position: static !important;
            inset: auto !important;
            width: 36px !important;
            height: 36px !important;
            min-width: 36px !important;
            min-height: 36px !important;
            max-width: 36px !important;
            max-height: 36px !important;
            flex: 0 0 36px !important;
            margin: 0 12px 0 0 !important;
            padding: 0 !important;
            border-radius: 4px !important;
            overflow: hidden !important;
            background: transparent !important;
            box-shadow: none !important;
        }

        [data-shelf="shelf"] [data-encore-id="box"] [data-testid="card-image"],
        [data-testid="component-shelf"] [data-encore-id="box"] [data-testid="card-image"] {
            position: static !important;
            inset: auto !important;
            width: 36px !important;
            height: 36px !important;
            min-width: 36px !important;
            min-height: 36px !important;
            object-fit: cover !important;
            border-radius: 4px !important;
            display: block !important;
            opacity: 1 !important;
            visibility: visible !important;
        }

        /* Title & Artist Container - Two line stack like real tracklist row */
        [data-shelf="shelf"] [data-encore-id="box"] .Qydlc5pVCHpKnq9lXzkJ,
        [data-testid="component-shelf"] [data-encore-id="box"] .Qydlc5pVCHpKnq9lXzkJ {
            position: static !important;
            inset: auto !important;
            top: auto !important;
            bottom: auto !important;
            left: auto !important;
            right: auto !important;
            display: flex !important;
            flex-direction: column !important;
            justify-content: center !important;
            align-items: flex-start !important;
            flex: 1 1 auto !important;
            min-width: 0 !important;
            width: auto !important;
            height: auto !important;
            margin: 0 !important;
            padding: 0 !important;
            gap: 2px !important;
            overflow: hidden !important;
            opacity: 1 !important;
            visibility: visible !important;
            pointer-events: auto !important;
        }

        /* Title line */
        [data-shelf="shelf"] [data-encore-id="box"] .Qydlc5pVCHpKnq9lXzkJ > a,
        [data-testid="component-shelf"] [data-encore-id="box"] .Qydlc5pVCHpKnq9lXzkJ > a {
            display: inline-block !important;
            max-width: 100% !important;
            overflow: hidden !important;
            text-overflow: ellipsis !important;
            white-space: nowrap !important;
            text-decoration: none !important;
            color: #ffffff !important;
            line-height: 1.2 !important;
            opacity: 1 !important;
            visibility: visible !important;
            pointer-events: auto !important;
        }

        [data-shelf="shelf"] [data-encore-id="box"] .Qydlc5pVCHpKnq9lXzkJ h2,
        [data-testid="component-shelf"] [data-encore-id="box"] .Qydlc5pVCHpKnq9lXzkJ h2 {
            font-size: 14px !important;
            font-weight: 500 !important;
            line-height: 1.2 !important;
            margin: 0 !important;
            padding: 0 !important;
            color: #ffffff !important;
            overflow: hidden !important;
            text-overflow: ellipsis !important;
            white-space: nowrap !important;
            display: inline !important;
            opacity: 1 !important;
            visibility: visible !important;
        }

        /* Subtitle line (Release Type + Artists) */
        [data-shelf="shelf"] [data-encore-id="box"] .pGWtQzUppZgD_MA6nghl,
        [data-testid="component-shelf"] [data-encore-id="box"] .pGWtQzUppZgD_MA6nghl {
            position: static !important;
            inset: auto !important;
            display: flex !important;
            flex-direction: row !important;
            align-items: center !important;
            max-width: 100% !important;
            gap: 6px !important;
            font-size: 12px !important;
            color: #b3b3b3 !important;
            margin: 0 !important;
            padding: 0 !important;
            overflow: hidden !important;
            text-overflow: ellipsis !important;
            white-space: nowrap !important;
            opacity: 1 !important;
            visibility: visible !important;
        }

        [data-shelf="shelf"] [data-encore-id="box"] .IT293LmT7u1NWgpnye6O,
        [data-testid="component-shelf"] [data-encore-id="box"] .IT293LmT7u1NWgpnye6O {
            font-size: 10px !important;
            text-transform: uppercase !important;
            letter-spacing: 0.5px !important;
            padding: 1px 4px !important;
            border-radius: 2px !important;
            background: rgba(255, 255, 255, 0.08) !important;
            color: #a7a7a7 !important;
            flex-shrink: 0 !important;
            line-height: 1 !important;
            display: inline-block !important;
            opacity: 1 !important;
            visibility: visible !important;
        }

        [data-shelf="shelf"] [data-encore-id="box"] .EnqYLTN9mgYMUREALKJT,
        [data-testid="component-shelf"] [data-encore-id="box"] .EnqYLTN9mgYMUREALKJT {
            display: inline !important;
            overflow: hidden !important;
            text-overflow: ellipsis !important;
            white-space: nowrap !important;
            color: #b3b3b3 !important;
            font-size: 12px !important;
            opacity: 1 !important;
            visibility: visible !important;
        }
        [data-shelf="shelf"] [data-encore-id="box"] .EnqYLTN9mgYMUREALKJT a,
        [data-testid="component-shelf"] [data-encore-id="box"] .EnqYLTN9mgYMUREALKJT a {
            color: #b3b3b3 !important;
            text-decoration: none !important;
            font-size: 12px !important;
            opacity: 1 !important;
            visibility: visible !important;
        }
        [data-shelf="shelf"] [data-encore-id="box"] .EnqYLTN9mgYMUREALKJT a:hover,
        [data-testid="component-shelf"] [data-encore-id="box"] .EnqYLTN9mgYMUREALKJT a:hover {
            color: #ffffff !important;
            text-decoration: underline !important;
        }

        /* Footer (Right-side Action Controls) - Reset native absolute positioning */
        [data-shelf="shelf"] [data-encore-id="box"] > footer,
        [data-testid="component-shelf"] [data-encore-id="box"] > footer {
            position: static !important;
            inset: auto !important;
            top: auto !important;
            bottom: auto !important;
            left: auto !important;
            right: auto !important;
            display: flex !important;
            flex-direction: row !important;
            align-items: center !important;
            margin: 0 0 0 16px !important;
            padding: 0 !important;
            flex-shrink: 0 !important;
            width: auto !important;
            height: auto !important;
            background: transparent !important;
            opacity: 1 !important;
            visibility: visible !important;
            pointer-events: auto !important;
        }

        [data-shelf="shelf"] [data-encore-id="box"] .X0FNmCJtK2D_kjATJajP,
        [data-shelf="shelf"] [data-encore-id="box"] .buiXavLpWsxUDu7qnGhT,
        [data-testid="component-shelf"] [data-encore-id="box"] .X0FNmCJtK2D_kjATJajP,
        [data-testid="component-shelf"] [data-encore-id="box"] .buiXavLpWsxUDu7qnGhT {
            position: static !important;
            inset: auto !important;
            top: auto !important;
            bottom: auto !important;
            left: auto !important;
            right: auto !important;
            display: flex !important;
            flex-direction: row !important;
            align-items: center !important;
            gap: 6px !important;
            opacity: 1 !important;
            visibility: visible !important;
            pointer-events: auto !important;
            margin: 0 !important;
            padding: 0 !important;
            width: auto !important;
            height: auto !important;
        }

        [data-shelf="shelf"] [data-encore-id="box"] .I81EGDJR8KmrfN6Ehd7U,
        [data-testid="component-shelf"] [data-encore-id="box"] .I81EGDJR8KmrfN6Ehd7U {
            display: flex !important;
            align-items: center !important;
            margin-right: 6px !important;
        }
        [data-shelf="shelf"] [data-encore-id="box"] .J80nCplSTCHJKRJJ1N2v,
        [data-testid="component-shelf"] [data-encore-id="box"] .J80nCplSTCHJKRJJ1N2v {
            display: flex !important;
            align-items: center !important;
            gap: 4px !important;
        }

        /* Buttons - Always visible & nicely proportioned */
        [data-shelf="shelf"] [data-encore-id="box"] button,
        [data-testid="component-shelf"] [data-encore-id="box"] button {
            opacity: 1 !important;
            visibility: visible !important;
            pointer-events: auto !important;
            transform: none !important;
        }

        [data-shelf="shelf"] [data-encore-id="box"] button[data-testid="more-button"],
        [data-shelf="shelf"] [data-encore-id="box"] button[data-testid="add-button"],
        [data-testid="component-shelf"] [data-encore-id="box"] button[data-testid="more-button"],
        [data-testid="component-shelf"] [data-encore-id="box"] button[data-testid="add-button"] {
            width: 28px !important;
            height: 28px !important;
            min-width: 28px !important;
            min-height: 28px !important;
            padding: 0 !important;
            display: inline-flex !important;
            align-items: center !important;
            justify-content: center !important;
            color: #b3b3b3 !important;
            background: transparent !important;
            border: none !important;
        }
        [data-shelf="shelf"] [data-encore-id="box"] button[data-testid="more-button"]:hover,
        [data-shelf="shelf"] [data-encore-id="box"] button[data-testid="add-button"]:hover,
        [data-testid="component-shelf"] [data-encore-id="box"] button[data-testid="more-button"]:hover,
        [data-testid="component-shelf"] [data-encore-id="box"] button[data-testid="add-button"]:hover {
            color: #ffffff !important;
        }
        [data-shelf="shelf"] [data-encore-id="box"] button[data-testid="more-button"] svg,
        [data-shelf="shelf"] [data-encore-id="box"] button[data-testid="add-button"] svg,
        [data-testid="component-shelf"] [data-encore-id="box"] button[data-testid="more-button"] svg,
        [data-testid="component-shelf"] [data-encore-id="box"] button[data-testid="add-button"] svg {
            width: 16px !important;
            height: 16px !important;
        }

        [data-shelf="shelf"] [data-encore-id="box"] .IyKduSdyxTr1P31UR6Zx,
        [data-shelf="shelf"] [data-encore-id="box"] .ztYqUDd1sSSciiGjjeuc,
        [data-testid="component-shelf"] [data-encore-id="box"] .IyKduSdyxTr1P31UR6Zx,
        [data-testid="component-shelf"] [data-encore-id="box"] .ztYqUDd1sSSciiGjjeuc {
            display: inline-flex !important;
            align-items: center !important;
            justify-content: center !important;
            margin: 0 !important;
            padding: 0 !important;
        }

        [data-shelf="shelf"] [data-encore-id="box"] button[data-testid="play-button"],
        [data-testid="component-shelf"] [data-encore-id="box"] button[data-testid="play-button"] {
            width: 28px !important;
            height: 28px !important;
            min-width: 28px !important;
            min-height: 28px !important;
            border-radius: 50% !important;
            display: inline-flex !important;
            align-items: center !important;
            justify-content: center !important;
            padding: 0 !important;
            transform: none !important;
        }
        [data-shelf="shelf"] [data-encore-id="box"] button[data-testid="play-button"] span,
        [data-testid="component-shelf"] [data-encore-id="box"] button[data-testid="play-button"] span {
            width: 100% !important;
            height: 100% !important;
            display: inline-flex !important;
            align-items: center !important;
            justify-content: center !important;
            padding: 0 !important;
        }
        [data-shelf="shelf"] [data-encore-id="box"] button[data-testid="play-button"] svg,
        [data-testid="component-shelf"] [data-encore-id="box"] button[data-testid="play-button"] svg {
            width: 14px !important;
            height: 14px !important;
        }

        /* === SPOTIFY ENCORE CARDS (card__on-click) COMPACT 28PX ROW VIEW === */
        [data-shelf="shelf"] [data-testid="grid-container"] > div:has([class*="card__on-click"]),
        [data-shelf="shelf"] [data-testid="grid-container"] > div:has([data-encore-id="card"]),
        [data-testid="component-shelf"] [data-testid="grid-container"] > div:has([class*="card__on-click"]),
        [data-testid="component-shelf"] [data-testid="grid-container"] > div:has([data-encore-id="card"]) {
            height: 28px !important;
            min-height: 28px !important;
            max-height: 28px !important;
            overflow: hidden !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]),
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]),
        [data-shelf="shelf"] [data-encore-id="card"],
        [data-testid="component-shelf"] [data-encore-id="card"] {
            display: flex !important;
            flex-direction: row !important;
            align-items: center !important;
            justify-content: flex-start !important;
            width: 100% !important;
            height: 28px !important;
            min-height: 28px !important;
            max-height: 28px !important;
            padding: 0 36px 0 8px !important;
            margin: 0 !important;
            gap: 8px !important;
            border-radius: 4px !important;
            border-bottom: 1px solid rgba(255, 255, 255, 0.05) !important;
            background: transparent !important;
            position: relative !important;
            overflow: hidden !important;
            box-sizing: border-box !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]):hover,
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]):hover,
        [data-shelf="shelf"] [data-encore-id="card"]:hover,
        [data-testid="component-shelf"] [data-encore-id="card"]:hover {
            background-color: hsla(0, 0%, 100%, 0.07) !important;
        }

        [data-shelf="shelf"] [class*="card__on-click"],
        [data-testid="component-shelf"] [class*="card__on-click"],
        [data-shelf="shelf"] [class*="card__button"],
        [data-testid="component-shelf"] [class*="card__button"] {
            position: absolute !important;
            inset: 0 !important;
            width: 100% !important;
            height: 28px !important;
            min-height: 28px !important;
            max-height: 28px !important;
            margin: 0 !important;
            padding: 0 !important;
            z-index: 1 !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]) > div:not([class*="card__on-click"]):not([class*="card__button"]):has(img):has([id^="card-title-"]),
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]) > div:not([class*="card__on-click"]):not([class*="card__button"]):has(img):has([id^="card-title-"]),
        [data-shelf="shelf"] [data-encore-id="card"] > div:not([class*="card__on-click"]):not([class*="card__button"]):has(img):has([data-encore-id="cardTitle"]),
        [data-testid="component-shelf"] [data-encore-id="card"] > div:not([class*="card__on-click"]):not([class*="card__button"]):has(img):has([data-encore-id="cardTitle"]) {
            display: flex !important;
            flex-direction: row !important;
            align-items: center !important;
            gap: 8px !important;
            width: 100% !important;
            height: 28px !important;
            min-height: 28px !important;
            max-height: 28px !important;
            margin: 0 !important;
            padding: 0 !important;
            overflow: hidden !important;
            position: static !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]) div:has(img):not(:has([id^="card-title-"])):not(:has([data-encore-id="cardTitle"])),
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]) div:has(img):not(:has([id^="card-title-"])):not(:has([data-encore-id="cardTitle"])),
        [data-shelf="shelf"] [data-encore-id="card"] div:has(img):not(:has([id^="card-title-"])):not(:has([data-encore-id="cardTitle"])),
        [data-testid="component-shelf"] [data-encore-id="card"] div:has(img):not(:has([id^="card-title-"])):not(:has([data-encore-id="cardTitle"])) {
            position: static !important;
            inset: auto !important;
            width: 20px !important;
            min-width: 20px !important;
            max-width: 20px !important;
            height: 20px !important;
            min-height: 20px !important;
            max-height: 20px !important;
            flex: 0 0 20px !important;
            padding: 0 !important;
            padding-bottom: 0 !important;
            margin: 0 !important;
            aspect-ratio: auto !important;
            border-radius: 2px !important;
            background: transparent !important;
            box-shadow: none !important;
            overflow: visible !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]) div:has(img):not(:has(button)):not(:has([id^="card-title-"])),
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]) div:has(img):not(:has(button)):not(:has([id^="card-title-"])) {
            overflow: hidden !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]) img,
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]) img,
        [data-shelf="shelf"] [data-encore-id="card"] img,
        [data-testid="component-shelf"] [data-encore-id="card"] img {
            position: static !important;
            inset: auto !important;
            width: 20px !important;
            height: 20px !important;
            min-width: 20px !important;
            min-height: 20px !important;
            max-width: 20px !important;
            max-height: 20px !important;
            object-fit: cover !important;
            border-radius: 2px !important;
            display: block !important;
            margin: 0 !important;
            padding: 0 !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]) div:has(> div > [data-testid="play-button"]):not(:has(img)),
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]) div:has(> div > [data-testid="play-button"]):not(:has(img)) {
            position: static !important;
            width: auto !important;
            height: auto !important;
            margin: 0 !important;
            padding: 0 !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]) div:has(> button[data-testid="play-button"]):not(:has(img)),
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]) div:has(> button[data-testid="play-button"]):not(:has(img)),
        [data-shelf="shelf"] [data-encore-id="card"] div:has(> button[data-testid="play-button"]):not(:has(img)),
        [data-testid="component-shelf"] [data-encore-id="card"] div:has(> button[data-testid="play-button"]):not(:has(img)) {
            position: absolute !important;
            inset: auto !important;
            right: 6px !important;
            top: 50% !important;
            transform: translateY(-50%) !important;
            margin: 0 !important;
            padding: 0 !important;
            width: 22px !important;
            height: 22px !important;
            opacity: 1 !important;
            visibility: visible !important;
            pointer-events: auto !important;
            z-index: 3 !important;
            display: flex !important;
            align-items: center !important;
            justify-content: center !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]) button[data-testid="play-button"],
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]) button[data-testid="play-button"],
        [data-shelf="shelf"] [data-encore-id="card"] button[data-testid="play-button"],
        [data-testid="component-shelf"] [data-encore-id="card"] button[data-testid="play-button"] {
            width: 22px !important;
            height: 22px !important;
            min-width: 22px !important;
            min-height: 22px !important;
            padding: 0 !important;
            border-radius: 50% !important;
            display: inline-flex !important;
            align-items: center !important;
            justify-content: center !important;
            transform: none !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]) button[data-testid="play-button"] svg,
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]) button[data-testid="play-button"] svg,
        [data-shelf="shelf"] [data-encore-id="card"] button[data-testid="play-button"] svg,
        [data-testid="component-shelf"] [data-encore-id="card"] button[data-testid="play-button"] svg {
            width: 12px !important;
            height: 12px !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]) div:has([id^="card-title-"]):not(:has(img)):not(:has([class*="card__on-click"])),
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]) div:has([id^="card-title-"]):not(:has(img)):not(:has([class*="card__on-click"])),
        [data-shelf="shelf"] [data-encore-id="card"] div:has([data-encore-id="cardTitle"]):not(:has(img)):not(:has([class*="card__on-click"])),
        [data-testid="component-shelf"] [data-encore-id="card"] div:has([data-encore-id="cardTitle"]):not(:has(img)):not(:has([class*="card__on-click"])) {
            position: static !important;
            display: flex !important;
            flex-direction: row !important;
            align-items: center !important;
            gap: 8px !important;
            flex: 1 1 auto !important;
            min-width: 0 !important;
            width: auto !important;
            height: 28px !important;
            max-height: 28px !important;
            margin: 0 !important;
            padding: 0 !important;
            overflow: hidden !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]) a,
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]) a,
        [data-shelf="shelf"] [data-encore-id="card"] a,
        [data-testid="component-shelf"] [data-encore-id="card"] a {
            position: relative !important;
            z-index: 2 !important;
            flex: 0 1 auto !important;
            min-width: 0 !important;
            max-width: 100% !important;
            white-space: nowrap !important;
            overflow: hidden !important;
            text-overflow: ellipsis !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]) [id^="card-title-"],
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]) [id^="card-title-"],
        [data-shelf="shelf"] [data-encore-id="card"] [data-encore-id="cardTitle"],
        [data-testid="component-shelf"] [data-encore-id="card"] [data-encore-id="cardTitle"] {
            font-size: 13px !important;
            line-height: 28px !important;
            white-space: nowrap !important;
            overflow: hidden !important;
            text-overflow: ellipsis !important;
            -webkit-line-clamp: 1 !important;
            margin: 0 !important;
            padding: 0 !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]) [id^="card-subtitle-"],
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]) [id^="card-subtitle-"],
        [data-shelf="shelf"] [data-encore-id="card"] [data-encore-id="cardSubtitle"],
        [data-testid="component-shelf"] [data-encore-id="card"] [data-encore-id="cardSubtitle"] {
            font-size: 12px !important;
            line-height: 28px !important;
            white-space: nowrap !important;
            overflow: hidden !important;
            text-overflow: ellipsis !important;
            -webkit-line-clamp: 1 !important;
            margin: 0 !important;
            padding: 0 !important;
            color: #b3b3b3 !important;
            flex: 0 1 auto !important;
            min-width: 0 !important;
        }

        [data-shelf="shelf"] div:has(> [class*="card__on-click"]) [id^="card-title-"] *,
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]) [id^="card-title-"] *,
        [data-shelf="shelf"] div:has(> [class*="card__on-click"]) [id^="card-subtitle-"] *,
        [data-testid="component-shelf"] div:has(> [class*="card__on-click"]) [id^="card-subtitle-"] * {
            display: inline !important;
            white-space: nowrap !important;
            line-height: inherit !important;
        }

        /* === SPOTIFY LISTENED ITEM STYLES === */
        [data-testid="tracklist-row"].spotify-played-row,
        [data-encore-id="listRow"].spotify-played-row,
        div[role="row"].spotify-played-row,
        [data-encore-id="box"].spotify-played-row {
            background-color: #24311B !important;
        }

        [data-testid="tracklist-row"].spotify-played-row:hover,
        [data-encore-id="listRow"].spotify-played-row:hover,
        div[role="row"].spotify-played-row:hover,
        [data-encore-id="box"].spotify-played-row:hover {
            background-color: #2D3E22 !important;
        }

        [data-testid="tracklist-row"].spotify-currently-playing,
        [data-encore-id="listRow"].spotify-currently-playing,
        div[role="row"].spotify-currently-playing,
        [data-encore-id="box"].spotify-currently-playing,
        [data-testid="tracklist-row"].spotify-played-row.spotify-currently-playing,
        [data-encore-id="listRow"].spotify-played-row.spotify-currently-playing,
        div[role="row"].spotify-played-row.spotify-currently-playing,
        [data-encore-id="box"].spotify-played-row.spotify-currently-playing {
            background-color: rgba(255, 215, 0, 0.22) !important;
        }

        [data-testid="tracklist-row"].spotify-currently-playing:hover,
        [data-encore-id="listRow"].spotify-currently-playing:hover,
        div[role="row"].spotify-currently-playing:hover,
        [data-encore-id="box"].spotify-currently-playing:hover,
        [data-testid="tracklist-row"].spotify-played-row.spotify-currently-playing:hover,
        [data-encore-id="listRow"].spotify-played-row.spotify-currently-playing:hover,
        div[role="row"].spotify-played-row.spotify-currently-playing:hover,
        [data-encore-id="box"].spotify-played-row.spotify-currently-playing:hover {
            background-color: rgba(255, 215, 0, 0.3) !important;
        }

        .spotify-listened-badge {
            background-color: #A4E139 !important; color: #000000 !important; font-size: 10px !important;
            padding: 2px 6px !important; border-radius: 4px !important; margin-left: 8px !important; margin-right: 8px !important;
            font-weight: bold !important; z-index: 10 !important; display: inline-flex !important;
            align-items: center !important; height: fit-content !important; letter-spacing: 0.5px;
            white-space: nowrap !important;
        }

        .spotify-listened-badge.card-badge {
            margin-left: 6px !important;
            margin-right: 6px !important;
            font-size: 9px !important;
            padding: 1px 5px !important;
            flex-shrink: 0 !important;
        }

        .spotify-release-date {
            font-size: 11px !important;
            color: #a7a7a7 !important;
            margin-right: 8px !important;
            margin-left: 4px !important;
            white-space: nowrap !important;
            display: inline-flex !important;
            align-items: center !important;
            line-height: 1 !important;
            font-variant-numeric: tabular-nums !important;
            pointer-events: none !important;
            opacity: 0.85 !important;
        }

        .sc-copy-track-btn:hover {
            background-color: hsla(0, 0%, 100%, 0.1) !important;
            color: #fff !important;
        }

        /* === DOWNLOAD BUTTON === */
        .spotify-download-btn {
            display: inline-flex;
            align-items: center;
            justify-content: center;
            width: 28px;
            height: 28px;
            border: none;
            background: transparent;
            color: #b3b3b3;
            cursor: pointer;
            border-radius: 50%;
            padding: 0;
            margin-right: 2px;
            flex-shrink: 0;
            transition: color 0.15s ease, transform 0.15s ease, background 0.15s ease;
        }
        .spotify-np-download-btn {
            margin-left: 4px;
            margin-right: 2px;
        }
        .spotify-download-btn:hover {
            color: #1DB954;
            transform: scale(1.15);
            background: transparent;
        }
        .spotify-download-btn:active {
            transform: scale(0.92);
        }
        .spotify-download-btn svg {
            width: 16px;
            height: 16px;
            fill: currentColor;
            display: block;
            pointer-events: none;
        }
        .spotify-download-btn.downloading {
            color: #ffa500;
            pointer-events: none;
            animation: spdl-pulse 0.8s ease-in-out infinite alternate;
        }
        @keyframes spdl-pulse {
            from { opacity: 1; }
            to   { opacity: 0.35; }
        }

        .kdahCpbiM6gtj2bDkdBy,
        [data-testid="track-list"],
        [data-testid="track-list"] > div,
        .os-viewport > div {
            padding-bottom: 0 !important;
            margin-bottom: 0 !important;
        }
    `;

  music.styles = { apply: () => lib.dom.addStyle(css) };
})();
