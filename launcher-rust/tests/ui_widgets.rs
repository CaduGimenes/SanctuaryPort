#![allow(clippy::unwrap_used, clippy::expect_used)]
//! The settings widgets: what they emit when the user acts on them.

mod common;

use iced::{Element, Size};
use iced_test::core::Settings;
use iced_test::simulator::{simulator, Simulator};
use sanctuaryport_launcher::core::options::UPSCALERS;
use sanctuaryport_launcher::ui::app::Message;
use sanctuaryport_launcher::ui::pages::Page;
use sanctuaryport_launcher::ui::widgets::modal::ModalMessage;
use sanctuaryport_launcher::ui::widgets::{self, ModalKind};
use serde_json::{json, Value};

/// Renders `view`, clicks the widget showing `label` and returns what it emitted.
fn click(view: Element<'_, Message>, label: &str) -> Vec<Message> {
    let mut ui = simulator(view);
    ui.click(label)
        .unwrap_or_else(|error| panic!("click {label:?}: {error:?}"));
    ui.into_messages().collect()
}

#[test]
fn select_emits_set_with_the_value_not_the_label() {
    // The simulator cannot open a pick_list overlay reliably, so the label -> value mapping the
    // widget's `on_select` runs is tested directly; the widget itself is built to prove it renders.
    let _view = widgets::select("upscaler", UPSCALERS, "fsr3", "en");
    let message = widgets::select_message(
        "upscaler",
        UPSCALERS,
        "en",
        "TAA (native resolution anti-aliasing)",
    );
    assert!(
        matches!(&message, Some(Message::Set(key, Value::String(value))) if key == "upscaler" && value == "taa"),
        "{message:?}"
    );
    let russian = widgets::select_message("upscaler", UPSCALERS, "ru", "Выключен");
    assert!(
        matches!(&russian, Some(Message::Set(_, Value::String(value))) if value == "off"),
        "{russian:?}"
    );
    assert!(widgets::select_message("upscaler", UPSCALERS, "en", "nope").is_none());
}

#[test]
fn a_check_box_sends_a_bool() {
    // An ini switch too: the store writes the bool as "1" / "0".
    let dir = tempfile::tempdir().unwrap();
    let mut state = common::state(dir.path());
    common::open(&mut state, Page::Game);
    let sent = common::messages(&state, "Unlock all cosmetics and transmogs");
    assert!(
        sent.iter().any(
            |message| matches!(message, Message::Set(key, value) if key == "unlock_cosmetics" && *value == json!(true))
        ),
        "{sent:?}"
    );
    let messages = click(
        widgets::checkbox(false, "fx", "Effects", false, Some("hint")),
        "Effects",
    );
    assert!(matches!(&messages[0], Message::Set(key, Value::Bool(true)) if key == "fx"));
}

#[test]
fn other_platform_cosmetics_are_one_switch_off_by_default() {
    // Game page, right after "Unlock all cosmetics and transmogs"; run.py runs cosmetics.py
    // unlock-other when it is on. Neutral wording: no other edition's franchise names.
    let dir = tempfile::tempdir().unwrap();
    let mut state = common::state(dir.path());
    assert!(!state.store.flag("unlock_other_platforms"));
    common::open(&mut state, Page::Game);
    let label = "Unlock cosmetics of other platform editions";
    let view = sanctuaryport_launcher::ui::app::view(&state);
    let mut ui = Simulator::with_size(Settings::default(), Size::new(1280.0, 4000.0), view);
    let below = ui.find(label).unwrap().bounds();
    let above = ui
        .find("Unlock all cosmetics and transmogs")
        .unwrap()
        .bounds();
    assert!(below.y > above.y, "{below:?} {above:?}");
    ui.click(label).unwrap();
    let sent: Vec<_> = ui.into_messages().collect();
    assert!(
        sent.iter().any(
            |message| matches!(message, Message::Set(key, value) if key == "unlock_other_platforms" && *value == json!(true))
        ),
        "{sent:?}"
    );
    let i18n: Value = serde_json::from_str(include_str!("../assets/i18n.json")).unwrap();
    let keys = i18n["extra"]["pt"].as_object().unwrap().keys();
    let hints: Vec<_> = keys
        .filter(|key| key.starts_with("A pet, wings, a portrait frame"))
        .collect();
    assert_eq!(hints.len(), 1);
    let mut texts = vec![label.to_string(), hints[0].clone()];
    for key in [label, hints[0].as_str()] {
        for lang in [
            "pt", "es", "pl", "fr", "de", "it", "tr", "ar", "zh", "ja", "ko", "id", "cs",
        ] {
            let text = i18n["extra"][lang][key].as_str();
            texts.push(text.unwrap_or_else(|| panic!("{lang}: {key}")).to_string());
        }
        texts.push(
            i18n["ru"][key]
                .as_str()
                .unwrap_or_else(|| panic!("ru: {key}"))
                .to_string(),
        );
    }
    for text in texts.iter().map(|text| text.to_lowercase()) {
        for name in [
            "nintendo", "switch", "zelda", "ganon", "triforce", "cucco", "gerudo", "amiibo",
        ] {
            assert!(!text.contains(name), "{name} in {text}");
        }
    }
}

#[test]
fn a_check_box_sits_at_the_end_of_its_row() {
    // Mockup `.row` with `.cb`: the name first, the box at the row's end; mirrored right to left.
    for rtl in [false, true] {
        let row = widgets::checkbox(rtl, "vsync", "Vsync", true, Some("A note."));
        let mut ui = Simulator::with_size(Settings::default(), Size::new(600.0, 200.0), row);
        let boxed = ui
            .find(iced_test::selector::id(widgets::row::control_id("Vsync")))
            .unwrap()
            .bounds();
        let name = ui.find("Vsync").unwrap().bounds();
        if rtl {
            assert!(
                boxed.x.abs() < 0.5 && name.x > boxed.x,
                "{boxed:?}, {name:?}"
            );
        } else {
            assert!(
                (boxed.x + boxed.width - 600.0).abs() < 0.5 && name.x < boxed.x,
                "{boxed:?}, {name:?}"
            );
        }
    }
}

#[test]
fn a_long_control_leaves_the_row_name_its_floor() {
    // N1 (R98): the control takes its natural width but never the name's last 120 px, and a
    // word longer than the name's room breaks inside it instead of running under the control.
    let long = "Automatic (NVIDIA GeForce RTX 4060 Laptop GPU: on)".to_string();
    let name = "Supercalifragilisticexpialidocious";
    let one_line = common::natural_size(name, None, 16.0);
    for rtl in [false, true] {
        let control = widgets::select_pairs("no_msaa", &[(String::new(), long.clone())], "");
        let row = widgets::row(rtl, name, control, None);
        let mut ui = Simulator::with_size(Settings::default(), Size::new(400.0, 200.0), row);
        let control = ui
            .find(iced_test::selector::id(widgets::row::control_id(name)))
            .unwrap()
            .bounds();
        let label = ui.find(name).unwrap().bounds();
        // The name's room: the row less the control and the gap between them.
        let room = if rtl {
            400.0 - (control.x + control.width)
        } else {
            control.x
        } - widgets::row::GAP;
        assert!(
            room >= 120.0 - 0.5,
            "rtl {rtl}: {room} left beside {control:?}"
        );
        let clear = if rtl {
            control.x + control.width <= label.x + 0.5
        } else {
            label.x + label.width <= control.x + 0.5
        };
        assert!(clear, "rtl {rtl}: {label:?} overlaps {control:?}");
        assert!(
            label.height > one_line.height * 1.5,
            "rtl {rtl}: the word stays on one line: {label:?}"
        );
    }
}

#[test]
fn folder_browse_emits_browse_with_the_key() {
    let view = widgets::folder(false, "game_dir", "Game folder", "", "Not set", None, "en");
    let messages = click(view, "Browse…");
    assert!(
        matches!(&messages[0], Message::Browse(key) if key == "game_dir"),
        "{messages:?}"
    );
}

#[test]
fn a_folder_field_holds_the_path_and_sends_what_is_typed() {
    let view = widgets::folder(
        false,
        "mods_dir",
        "Mods folder",
        r"D:\Mods",
        "Empty: mods/",
        None,
        "en",
    );
    let mut ui = simulator(view);
    let field = ui.find(r"D:\Mods").unwrap();
    assert!(
        matches!(field, iced_test::selector::Text::Input { .. }),
        "{field:?}"
    );
    // The click lands after the short path, so the typing goes at its end.
    ui.click(r"D:\Mods").unwrap();
    ui.typewrite("2");
    let messages: Vec<Message> = ui.into_messages().collect();
    assert!(
        matches!(messages.last(), Some(Message::Browsed(key, Some(path)))
            if key == "mods_dir" && path.as_path() == std::path::Path::new(r"D:\Mods2")),
        "{messages:?}"
    );
}

#[test]
fn folder_open_targets_the_folder_it_is_given() {
    let target = std::path::PathBuf::from("data").join("user");
    let view = widgets::folder(
        false,
        "user_dir",
        "Saves folder",
        "",
        "",
        Some(target.clone()),
        "en",
    );
    let messages = click(view, "Open");
    assert!(
        matches!(messages.as_slice(), [Message::OpenFolder(path)] if *path == target),
        "{messages:?}"
    );
    // Without one (an unset game folder) Open does nothing.
    let view = widgets::folder(false, "game_dir", "Game folder", "", "", None, "en");
    assert!(click(view, "Open").is_empty());
}

#[test]
fn modal_yes_no_emit_their_messages() {
    let yes_no = || ModalKind::YesNo {
        yes: Message::Save,
        no: Message::Stop,
    };
    let view = widgets::modal(yes_no(), "Title", "Body", "en");
    assert!(matches!(click(view, "Yes")[0], Message::Save));
    let view = widgets::modal(yes_no(), "Title", "Body", "en");
    assert!(matches!(click(view, "No")[0], Message::Stop));
    for kind in [ModalKind::Info, ModalKind::Error] {
        let view = widgets::modal(kind, "Title", "Body", "en");
        assert!(matches!(
            click(view, "OK")[0],
            Message::Modal(ModalMessage::Dismiss)
        ));
    }
}

#[test]
fn online_play_shows_its_fields_only_while_on_and_says_what_is_missing() {
    // Game > Players, below LAN play: off by default, and then no server or name box.
    let dir = tempfile::tempdir().unwrap();
    let mut state = common::state(dir.path());
    assert!(!state.store.flag("online_play"));
    common::open(&mut state, Page::Game);
    let size = Size::new(1280.0, 4000.0);
    let label = "Online play on a private server (experimental)";
    {
        let view = sanctuaryport_launcher::ui::app::view(&state);
        let mut ui = Simulator::with_size(Settings::default(), size, view);
        let below = ui.find(label).unwrap().bounds();
        let above = ui.find("LAN play (experimental)").unwrap().bounds();
        assert!(below.y > above.y, "{below:?} {above:?}");
        assert!(ui.find("Online name").is_err());
        ui.click(label).unwrap();
        let sent: Vec<_> = ui.into_messages().collect();
        assert!(
            sent.iter().any(
                |message| matches!(message, Message::Set(key, value) if key == "online_play" && *value == json!(true))
            ),
            "{sent:?}"
        );
    }

    // On, with no server and a name the runtime refuses: each note says so.
    state.store.set("online_play", json!(true));
    state.store.set("online_name", json!("1bad"));
    {
        let view = sanctuaryport_launcher::ui::app::view(&state);
        let mut ui = Simulator::with_size(Settings::default(), size, view);
        ui.find("Online name").unwrap();
        ui.find(
            "The server's host name or IP address, without a port or http://. \
             Needed to sign in: without it the game stays offline.",
        )
        .unwrap();
        ui.find(
            "Your name on the server: 3 to 16 letters, digits, _ or -, a letter first. \
             Local co-op players join as this name with their seat: Name-2, Name-3, Name-4. \
             This name cannot be used: the game will stay offline.",
        )
        .unwrap();
    }

    // Typing in the server box saves the text as it is.
    state.store.set("online_server", json!("d3"));
    state.store.set("online_name", json!("Nephalem"));
    let view = sanctuaryport_launcher::ui::app::view(&state);
    let mut ui = Simulator::with_size(Settings::default(), size, view);
    ui.find(
        "Your name on the server: 3 to 16 letters, digits, _ or -, a letter first. \
         Local co-op players join as this name with their seat: Name-2, Name-3, Name-4.",
    )
    .unwrap();
    ui.click("d3").unwrap();
    ui.typewrite("x");
    let sent: Vec<Message> = ui.into_messages().collect();
    assert!(
        matches!(sent.last(), Some(Message::Set(key, Value::String(text))) if key == "online_server" && text == "d3x"),
        "{sent:?}"
    );
}
