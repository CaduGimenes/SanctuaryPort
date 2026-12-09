//! The Game page: folders, save backups, the game language, audio, cheats and the game patches.
//!
//! Every read of the disk happens in `refresh_backups` and `refresh_game_patches`, which
//! `follow` calls; `view` only draws what they stored in the state.

use std::collections::BTreeSet;
use std::path::{Path, PathBuf};

use iced::widget::{button, column, pick_list, row as layout, text, text_input};
use iced::{Center, Element, Left, Right, Task};
use serde_json::{Map, Value};

use crate::core::env::online_name_ok;
use crate::core::game::game_profile;
use crate::core::i18n::{tr, tr_fmt};
use crate::core::options::LANGUAGES;
use crate::core::patches::{builtin_xml, game_patch_metas, selectable, PatchMeta, CHEAT_PREFIX};
use crate::core::profiles::{self, PadRecord, Profile, ASK, KEYBOARD, PADS_KEY};
use crate::core::save_backup::{list_backups, restore, KEEP};
use crate::core::save_restore;
use crate::core::seasons::{
    apply_mode, apply_tristram, days_left, event_window, rotated_season, rotation_days, today,
    SeasonMode, Window, EVENT_PREFIX, ROTATION_LENGTHS, SEASON_PREFIX, TRISTRAM_PATCH,
};
use crate::core::settings::mark_default_patches_offered;
use crate::ui::app::{Message, State};
use crate::ui::follow::{follow, Cause};
use crate::ui::play::{refuse_while_live, LiveAction};
use crate::ui::theme;
use crate::ui::widgets::{
    checkbox, choice_pairs, folder, min_width, row, section, section_fold, select_pairs,
    toggle_row, Modal, SELECT_MIN, SELECT_TEXT,
};

/// The note under the Game language row; the translation tables key on this text.
pub const LANGUAGE_NOTE: &str = "The language of the game's text and speech, on every start. Only the languages your dump ships are listed: each release has its own.";

/// The Installation row's note when no add-on is installed where the game looks for them; the
/// translation tables key on this text.
pub const NO_ADDONS_NOTE: &str = "No add-ons found. The Necromancer and the other add-ons need their own PKGs installed here (your copies), and the game's update 1.46 or later.";

/// The note under the controllers; the translation tables key on this text.
pub const PADS_NOTE: &str = "Players join in the order they press a button; the first is player 1. Each controller plays its own profile. Ask: that player chooses a profile, or makes a new one, in the game. A controller shows here once the launcher has seen it.";
/// The note under the profiles; the translation tables key on this text.
pub const PROFILES_NOTE: &str = "Each profile has its own saves and the name the game shows for its player (up to 16 characters). Profiles made in the game show here once it closes.";

/// The note under Game > Player > LAN play (experimental); the translation tables key on this text.
pub const LAN_PLAY_NOTE: &str = "The game's own LAN Play mode (main menu, R3: Network Settings): players on the same local network find each other with Find Game. Nothing goes online and no router port is opened. Read when the game starts.";

/// Game > Players > Online play (experimental) and its two fields; the translation tables key on
/// these texts.
pub const ONLINE_PLAY: &str = "Online play on a private server (experimental)";
pub const ONLINE_PLAY_NOTE: &str = "Signs the game in to a private server instead of PSN, for matchmaking and co-op with players anywhere. Diablo III 1.46 and 1.47 only. If the sign-in fails, the game stays offline. Read when the game starts.";
const ONLINE_SERVER: &str = "Server";
const ONLINE_SERVER_NOTE: &str = "The server's host name or IP address, without a port or http://.";
const ONLINE_NAME: &str = "Online name";
const ONLINE_NAME_NOTE: &str = "Your name on the server: 3 to 16 letters, digits, _ or -, a letter first. Local co-op players join as this name with their seat: Name-2, Name-3, Name-4.";
const ONLINE_MISSING: &str = "Needed to sign in: without it the game stays offline.";
const ONLINE_NAME_BAD: &str = "This name cannot be used: the game will stay offline.";

/// The Mystic patch (GitHub #79): Myriam joins the account in Act V again, not in Act I.
pub const MYSTIC_PATCH: &str = "Mystic only from Act V (story order)";
/// The note under the Mystic check box; the translation tables key on this text.
pub const MYSTIC_HINT: &str = "Myriam joins in Act V, as before; Adventure Mode also brings her. An account that already has her keeps her.";

/// The Mystic switch: the game patch, ticked like the offline events; nothing when the patch file
/// does not have it.
fn mystic_rows<'a>(state: &State, lang: &str) -> Element<'a, Message> {
    if !state
        .patches
        .selectable
        .iter()
        .any(|m| m.name == MYSTIC_PATCH)
    {
        return column![].into();
    }
    column![
        section(state.rtl, &tr(lang, "Story")),
        toggle_row(
            state.rtl,
            &format!(
                "{}  {}",
                tr(lang, MYSTIC_PATCH),
                crate::ui::pages::graphics::RESTART_MARK
            ),
            state.patches.chosen.contains(MYSTIC_PATCH),
            Some(|on| Message::PatchToggled(MYSTIC_PATCH.to_string(), on)),
            Some(&tr(lang, MYSTIC_HINT)),
        ),
    ]
    .spacing(2)
    .into()
}

/// Game patches of the current dump.
#[derive(Debug, Clone, Default)]
pub struct PatchesView {
    /// The title ID of the game the patches belong to; `None` without a known game.
    pub title_id: Option<String>,
    /// The patches the page offers, in file order.
    pub selectable: Vec<PatchMeta>,
    /// The names that are ticked.
    pub chosen: BTreeSet<String>,
    /// The game version the patches are for.
    pub version: String,
    /// The patch file the list came from.
    pub xml_name: String,
}

/// What the save backups row can do.
#[derive(Debug, Clone)]
pub enum BackupMessage {
    Refresh,
    Choose(String),
    Restore,
    RestoreConfirmed,
    /// The restore finished: the backup it made of the replaced saves, or why it failed.
    Restored(Result<Option<String>, String>),
}

/// The dialog title of a folder key's `Browse…`.
pub fn browse_prompt(key: &str) -> &'static str {
    match key {
        "update_dir" => "Choose the folder of the update (eboot.bin, sce_sys)",
        "user_dir" => "Choose the saves folder",
        "mods_dir" => "Choose the mods folder",
        "patches_dir" => "Choose the patches folder",
        "pkg_dir" => "Choose where PKGs are installed",
        _ => "Choose the folder with eboot.bin",
    }
}

fn user_dir(state: &State) -> PathBuf {
    state.paths.user_dir(&state.store.text("user_dir"))
}

// --- Players: profiles and the controllers that play them (GitHub #93, #86) ---

#[derive(Debug, Clone)]
pub enum ProfileMessage {
    /// A profile's name field: its id and the text typed.
    Rename(String, String),
    Add,
    /// Delete…: the profile's id (asks first).
    Delete(String),
    DeleteConfirmed(String),
    /// A controller's profile: its record key and a profile id or `ask`.
    Assign(String, String),
    /// Forget a controller that is not connected: its record key.
    Forget(String),
}

fn pad_records(state: &State) -> Vec<(String, PadRecord)> {
    profiles::pad_records(state.store.json(PADS_KEY).unwrap_or(&Value::Null))
}

fn set_pad_records(state: &mut State, records: &[(String, PadRecord)]) {
    state.store.set(PADS_KEY, profiles::pad_value(records));
}

/// The controllers SDL lists now (the tab pad's, while the Game page shows): each is remembered,
/// a new one asking, and marked as connected.
pub fn pads_seen(state: &mut State, devices: &[crate::core::joysticks::Device]) {
    let mut records = pad_records(state);
    let mut changed = false;
    let mut taken = Vec::new();
    for device in devices.iter().filter(|device| device.mapped) {
        let (new, i) = profiles::remember(
            &mut records,
            &device.name,
            &device.guid,
            &device.serial,
            &device.path,
            &taken,
        );
        changed |= new;
        taken.push(i);
    }
    if changed {
        set_pad_records(state, &records);
    }
    state.connected_pads = taken.iter().map(|&i| records[i].0.clone()).collect();
}

/// Reads the profile list of the saves folder (making it from the saves there are, the first
/// time).
pub(crate) fn refresh_profiles(state: &mut State) {
    let player_name = state.store.text("player_name");
    state.profiles = match profiles::read(&user_dir(state), &player_name) {
        Ok(list) => list,
        Err(e) => {
            state.log.push_text(&format!("Profiles: {e}\n"));
            Vec::new()
        }
    };
}

/// The profile list changed on disk: tell when writing it failed.
fn profiles_written(state: &mut State, result: std::io::Result<()>) {
    if let Err(e) = result {
        state.modal = Some(Modal::error(format!(
            "{}\n\n{e}",
            tr(&state.lang, "The profile list could not be saved.")
        )));
    }
}

pub fn profile_update(state: &mut State, message: ProfileMessage) -> Task<Message> {
    // The game adds to the list while it runs: the launcher leaves it alone until it closes.
    if state.game.is_live() {
        return Task::none();
    }
    let user = user_dir(state);
    match message {
        ProfileMessage::Rename(id, name) => {
            let result = profiles::rename(&user, &mut state.profiles, &id, &name);
            profiles_written(state, result);
        }
        ProfileMessage::Add => {
            let result = profiles::add(&user, &mut state.profiles, "").map(|_| ());
            profiles_written(state, result);
        }
        ProfileMessage::Delete(id) => {
            let Some(profile) = state.profiles.iter().find(|p| p.id == id) else {
                return Task::none();
            };
            state.modal = Some(Modal::confirm(
                tr_fmt(
                    &state.lang,
                    "Delete the profile {} and its saves? This cannot be undone; the save backups are kept.",
                    &[&profile.shown_name()],
                ),
                Message::Profile(ProfileMessage::DeleteConfirmed(id)),
            ));
        }
        ProfileMessage::DeleteConfirmed(id) => {
            state.modal = None;
            let result = profiles::delete(&user, &mut state.profiles, &id);
            profiles_written(state, result);
            // A controller that played it asks now.
            let mut records = pad_records(state);
            if records.iter().any(|(_, r)| r.profile == id) {
                for (_, record) in records.iter_mut().filter(|(_, r)| r.profile == id) {
                    record.profile = ASK.to_string();
                }
                set_pad_records(state, &records);
            }
        }
        ProfileMessage::Assign(key, profile) => {
            let mut records = pad_records(state);
            if let Some((_, record)) = records.iter_mut().find(|(k, _)| *k == key) {
                record.profile = profile;
                set_pad_records(state, &records);
            }
        }
        ProfileMessage::Forget(key) => {
            let mut records = pad_records(state);
            records.retain(|(k, _)| *k != key || k == KEYBOARD);
            set_pad_records(state, &records);
        }
    }
    Task::none()
}

/// A profile's label in the slot lists: its name, with its id when another has the same name.
fn profile_label(profile: &Profile, list: &[Profile]) -> String {
    let name = profile.shown_name();
    if list.iter().filter(|p| p.shown_name() == name).count() > 1 {
        format!("{name} ({})", profile.id)
    } else {
        name
    }
}

fn players_section<'a>(state: &State, lang: &str) -> Element<'a, Message> {
    let live = state.game.is_live();
    let mut body = column![section(state.rtl, &tr(lang, "Players"))].spacing(2);
    let pairs: Vec<(String, String)> = state
        .profiles
        .iter()
        .map(|p| (p.id.clone(), profile_label(p, &state.profiles)))
        .collect();
    let mut choices = vec![(ASK.to_string(), tr(lang, "Ask"))];
    choices.extend(pairs.iter().cloned());
    let records = pad_records(state);
    let last = records.len().saturating_sub(1);
    for (i, (key, record)) in records.iter().enumerate() {
        let connected = key == KEYBOARD || state.connected_pads.contains(key);
        let label = if key == KEYBOARD {
            tr(lang, "Keyboard and mouse")
        } else if connected {
            record.name.clone()
        } else {
            tr_fmt(lang, "{} (not connected)", &[&record.name])
        };
        let labels: Vec<String> = choices.iter().map(|(_, l)| l.clone()).collect();
        let selected = choices
            .iter()
            .find(|(value, _)| *value == record.profile)
            .map(|(_, l)| l.clone());
        let (pick_key, pick_choices) = (key.clone(), choices.clone());
        let pick = min_width(
            SELECT_MIN,
            pick_list(labels, selected, move |chosen: String| {
                pick_choices
                    .iter()
                    .find(|(_, l)| *l == chosen)
                    .map(|(value, _)| {
                        Message::Profile(ProfileMessage::Assign(pick_key.clone(), value.clone()))
                    })
                    .unwrap_or(Message::Noop)
            })
            .text_size(SELECT_TEXT)
            .style(theme::pick_list_dark),
        );
        let mut control = layout![pick].spacing(6).align_y(Center);
        if !connected {
            control = control.push(
                button(text(tr(lang, "Forget")))
                    .style(theme::button_flat)
                    .on_press(Message::Profile(ProfileMessage::Forget(key.clone()))),
            );
        }
        let mut notes = Vec::new();
        if key != KEYBOARD && profiles::may_mix_up(&records, i) {
            notes.push(tr(lang, "Another controller of this model has no serial number either: the two may be taken for each other."));
        }
        if record.profile != ASK
            && records[..i]
                .iter()
                .any(|(_, r)| r.profile == record.profile)
        {
            notes.push(tr(
                lang,
                "Another controller has this profile: the later one to join asks.",
            ));
        }
        if i == last {
            notes.push(tr(lang, PADS_NOTE));
        }
        let note = (!notes.is_empty()).then(|| notes.join(" "));
        body = body.push(row(state.rtl, &label, control.into(), note.as_deref()));
    }
    body = body.push(section(state.rtl, &tr(lang, "Profiles")));
    let last = state.profiles.len().saturating_sub(1);
    for (i, profile) in state.profiles.iter().enumerate() {
        let id = profile.id.clone();
        let mut field = text_input(&format!("Player {}", profile.id), &profile.name)
            .padding([6, 10])
            .width(SELECT_MIN)
            .style(theme::text_input_dark);
        let mut delete = button(text(tr(lang, "Delete"))).style(theme::button_flat);
        if !live {
            let rename_id = id.clone();
            field = field.on_input(move |name| {
                Message::Profile(ProfileMessage::Rename(rename_id.clone(), name))
            });
            // The last profile stays: slot 1 needs one.
            if state.profiles.len() > 1 {
                delete = delete.on_press(Message::Profile(ProfileMessage::Delete(id.clone())));
            }
        }
        let note = (i == last).then(|| tr(lang, PROFILES_NOTE));
        body = body.push(row(
            state.rtl,
            &tr_fmt(lang, "Profile {}", &[&profile.id]),
            layout![field, delete].spacing(6).align_y(Center).into(),
            note.as_deref(),
        ));
    }
    let mut add = button(text(tr(lang, "Add profile"))).style(theme::button_flat);
    if !live && state.profiles.len() < 64 {
        add = add.on_press(Message::Profile(ProfileMessage::Add));
    }
    body = body.push(row(
        state.rtl,
        "",
        add.into(),
        live.then(|| tr(lang, "Close the game to change the profiles."))
            .as_deref(),
    ));
    body.into()
}

// --- Save backups ---

/// Lists the backups of the saves folder and chooses the newest.
pub(crate) fn refresh_backups(state: &mut State) {
    if state.restoring_saves {
        return;
    }
    state.backup_details = save_restore::list(&user_dir(state), &state.paths.port_dir);
    state.backups = state.backup_details.iter().map(|s| s.key.clone()).collect();
    // Keep empty automatic directories visible as before; restoring one safely refuses it.
    for name in list_backups(&user_dir(state)) {
        if !state.backups.contains(&name) {
            state.backups.push(name);
        }
    }
    state.backup_choice = state.backups.first().cloned().unwrap_or_default();
}

/// Replaces the saves with backup `name`; returns the name of the backup of the replaced saves.
pub fn restore_saves(user_dir: &Path, name: &str) -> Result<Option<String>, String> {
    restore(user_dir, name, None)
        .map(|safety| {
            safety.and_then(|path| path.file_name().map(|n| n.to_string_lossy().into_owned()))
        })
        .map_err(|error| error.to_string())
}

/// Applies a save backups event.
pub fn backup_update(state: &mut State, message: BackupMessage) -> Task<Message> {
    let lang = state.lang.clone();
    match message {
        BackupMessage::Refresh if !state.restoring_saves => refresh_backups(state),
        BackupMessage::Choose(name) if !state.restoring_saves => state.backup_choice = name,
        BackupMessage::Refresh | BackupMessage::Choose(_) => {}
        BackupMessage::Restore => {
            if state.restoring_saves {
                return Task::none();
            }
            let name = state.backup_choice.clone();
            if name.is_empty() {
                return Task::none();
            }
            if refuse_while_live(state, LiveAction::RestoreSaves) {
                return Task::none();
            }
            let mut text = tr_fmt(
                &lang,
                "Replace the current saves with the backup {}? The current saves are backed up first.",
                &[&name],
            );
            if let Some(snapshot) = state.backup_details.iter().find(|s| s.key == name) {
                text += &format!("\n\n{}", snapshot.path.display());
                if state
                    .installation
                    .title_id()
                    .is_some_and(|id| backup_is_for_another_game(id, &snapshot.titles))
                {
                    text += &format!("\n\n{}", tr(&lang, "This backup is for a different game ID and may be incompatible. Game IDs will not be changed."));
                }
            }
            state.modal = Some(Modal::confirm(
                text,
                Message::Backup(BackupMessage::RestoreConfirmed),
            ));
        }
        BackupMessage::RestoreConfirmed => {
            if state.restoring_saves || refuse_while_live(state, LiveAction::RestoreSaves) {
                return Task::none();
            }
            state.modal = None;
            state.restoring_saves = true;
            let user = user_dir(state);
            let port = state.paths.port_dir.clone();
            let name = state.backup_choice.clone();
            return crate::ui::tasks::blocking_or(move || {
                save_restore::restore(&user, &port, &name, None)
                    .map(|path| path.map(|p| p.display().to_string()))
                    .map_err(|e| e.to_string())
            }, Err("Save restore stopped unexpectedly. Check the before-restore backup before trying again.".to_string()))
                .map(|result| Message::Backup(BackupMessage::Restored(result)));
        }
        BackupMessage::Restored(Ok(safety)) => {
            state.restoring_saves = false;
            // Every view of the saves folder follows, the trophies included; the backups are
            // listed again, which moves the choice: name the backup first.
            let name = state.backup_choice.clone();
            let saves = follow(state, Cause::Keys(&["user_dir"]));
            let mut body = tr_fmt(&lang, "Saves restored from {}.", &[&name]);
            if let Some(safety) = safety {
                body += &tr_fmt(&lang, " Previous saves: {}.", &[&safety]);
            }
            state.modal = Some(Modal::info(body));
            return saves;
        }
        BackupMessage::Restored(Err(error)) => {
            state.restoring_saves = false;
            state.modal = Some(Modal::error(tr_fmt(
                &lang,
                "Could not restore: {}",
                &[&error],
            )));
        }
    }
    Task::none()
}

// --- Game patches ---

fn saved_choice(state: &State, title_id: &str) -> Option<BTreeSet<String>> {
    let list = state
        .store
        .json("game_patches")?
        .get(title_id)?
        .as_array()?;
    Some(
        list.iter()
            .filter_map(|name| name.as_str().map(str::to_string))
            .collect(),
    )
}

/// The page's selection into the settings: the whole list for this game, in file order, without
/// the resolution and frame rate patches (the start adds those from `sanctuary.ini`).
pub fn store_game_patches(state: &mut State) {
    let Some(title_id) = state.patches.title_id.clone() else {
        return;
    };
    let names: Vec<Value> = state
        .patches
        .selectable
        .iter()
        .filter(|meta| state.patches.chosen.contains(&meta.name))
        .map(|meta| Value::String(meta.name.clone()))
        .collect();
    let mut all = match state.store.json("game_patches") {
        Some(Value::Object(map)) => map.clone(),
        _ => Map::new(),
    };
    all.insert(title_id.clone(), Value::Array(names));
    state.store.set("game_patches", Value::Object(all));
    let mut offered = Map::new();
    if let Some(saved) = state.store.json("patches_offered") {
        offered.insert("patches_offered".into(), saved.clone());
    }
    mark_default_patches_offered(&mut offered, &title_id);
    if let Some(list) = offered.remove("patches_offered") {
        state.store.set("patches_offered", list);
    }
}

/// Reads the built-in patches of the game in `state.installation` into `state.patches`, keeping
/// the selection of the game that was shown until now.
pub(crate) fn refresh_game_patches(state: &mut State) {
    store_game_patches(state);
    let (title_id, profile) = (
        state.installation.title_id().map(str::to_string),
        state.installation.profile(),
    );
    let (Some(title_id), Some(profile)) = (title_id, profile) else {
        state.patches = PatchesView::default();
        return;
    };
    let xml = builtin_xml(&state.paths, profile);
    let metas = game_patch_metas(&xml, profile.app_version).unwrap_or_default();
    let chosen = saved_choice(state, &title_id).unwrap_or_else(|| {
        metas
            .iter()
            .filter(|meta| meta.enabled_by_default)
            .map(|meta| meta.name.clone())
            .collect()
    });
    state.patches = PatchesView {
        title_id: Some(title_id),
        selectable: selectable(&metas),
        chosen,
        version: profile.app_version.to_string(),
        xml_name: xml
            .file_name()
            .map(|name| name.to_string_lossy().into_owned())
            .unwrap_or_default(),
    };
    apply_season_rules(state);
}

/// Ticks or unticks a patch.
pub fn patch_toggled(state: &mut State, name: &str, on: bool) {
    if on {
        // The steps of one cheat ("Cheat: Monster density x2", "... x3") are one patch with different
        // values: ticking one unticks the others.
        if let Some(stem) = cheat_step_stem(name) {
            state
                .patches
                .chosen
                .retain(|other| cheat_step_stem(other) != Some(stem));
        }
        state.patches.chosen.insert(name.to_string());
    } else {
        state.patches.chosen.remove(name);
    }
    store_game_patches(state);
}

/// The cheat a step of a stepped cheat belongs to: "Cheat: Monster density x3" is a step of
/// "Cheat: Monster density"; `None` for any other name.
fn cheat_step_stem(name: &str) -> Option<&str> {
    let (stem, factor) = name.strip_prefix(CHEAT_PREFIX)?.rsplit_once(" x")?;
    (!factor.is_empty() && factor.bytes().all(|b| b.is_ascii_digit())).then_some(stem)
}

// --- View ---

/// A folder row with its note under it.
pub fn folder_row<'a>(state: &State, key: &str, label: &str, note: &str) -> Element<'a, Message> {
    let value = state.store.text(key);
    // Python `open_path`: an empty saves folder opens `DATA_DIR/user`; an unset game or update
    // folder has nothing to open.
    let open = if key == "user_dir" {
        Some(state.paths.user_dir(&value))
    } else {
        (!value.is_empty()).then(|| PathBuf::from(&value))
    };
    column![
        folder(state.rtl, key, label, &value, "", open, &state.lang),
        text(note.to_string()).size(13).style(theme::text_muted)
    ]
    .spacing(2)
    .align_x(if state.rtl { Right } else { Left })
    .into()
}

fn backups_row(state: &State) -> Element<'_, Message> {
    let lang = state.lang.as_str();
    let choose = min_width(
        SELECT_MIN,
        pick_list(
            state.backups.clone(),
            (!state.backup_choice.is_empty()).then(|| state.backup_choice.clone()),
            |name| Message::Backup(BackupMessage::Choose(name)),
        )
        .text_size(SELECT_TEXT)
        .style(theme::pick_list_dark),
    );
    let restore = button(text(tr(lang, "Restore")))
        .style(theme::button_flat)
        .on_press(Message::Backup(BackupMessage::Restore));
    let refresh = button(text(tr(lang, "Refresh")))
        .style(theme::button_flat)
        .on_press(Message::Backup(BackupMessage::Refresh));
    let controls = row(
        state.rtl,
        &tr(lang, "Save backups"),
        layout![choose, restore, refresh]
            .spacing(6)
            .align_y(Center)
            .into(),
        Some(&tr_fmt(
            lang,
            "Automatic backups keep the last {} starts. Before-restore backups are kept separately and are never automatically deleted.",
            &[&KEEP.to_string()],
        )),
    );
    let mut body = column![controls].spacing(4);
    if let Some(snapshot) = state
        .backup_details
        .iter()
        .find(|s| s.key == state.backup_choice)
    {
        let titles = snapshot
            .titles
            .iter()
            .cloned()
            .collect::<Vec<_>>()
            .join(", ");
        body = body.push(
            text(tr_fmt(
                lang,
                "{} · {} files · {} bytes · Game IDs: {}",
                &[
                    &tr(lang, snapshot.source.label()),
                    &snapshot.files.to_string(),
                    &snapshot.bytes.to_string(),
                    &titles,
                ],
            ))
            .size(12),
        );
        body = body.push(
            text(format!(
                "{}\n{}",
                snapshot.time_label(),
                snapshot.path.display()
            ))
            .size(12),
        );
        if state
            .installation
            .title_id()
            .is_some_and(|id| backup_is_for_another_game(id, &snapshot.titles))
        {
            body = body.push(text(tr(lang, "This backup is for a different game ID and may be incompatible. Game IDs will not be changed.")).size(12));
        }
    }
    body.into()
}

pub fn view(state: &State) -> Element<'_, Message> {
    let lang = state.lang.as_str();
    let hint = |english: &str| tr(lang, english);
    let language = state.store.text("language");
    let (language_pairs, shown_language) = game_languages(state, &language, lang);
    let default_saves = state.paths.user_dir("").display().to_string();
    // The Python marks a row that needs a new start of the game with a small `restart` note.

    let mut page = column![
        install_section(state),
        section(state.rtl, &tr(lang, "Folders")),
        folder_row(
            state,
            "game_dir",
            &tr(lang, "Game folder"),
            &hint(
                "Your own dump of the game (eboot.bin, sce_module, sce_sys): SanctuaryPort, any region and version."
            ),
        ),
        folder_row(
            state,
            "update_dir",
            &tr(lang, "Update folder (optional)"),
            &hint(
                "Only if the update is dumped apart from the game: it is laid over the game folder without changing either. Leave empty when the game folder already has the update."
            ),
        ),
        folder_row(
            state,
            "user_dir",
            &tr(lang, "Saves folder"),
            &tr_fmt(
                lang,
                "Empty: {} (shader caches are kept there too).",
                &[&default_saves],
            ),
        ),
        section(state.rtl, &tr(lang, "Saves")),
        backups_row(state),
        checkbox(
            state.rtl,
            "unlock_cosmetics",
            &tr(lang, "Unlock all cosmetics and transmogs"),
            state.store.flag("unlock_cosmetics"),
            Some(&hint(
                "Every wing, pet, pennant and portrait frame of the game, season rewards included, and every legendary and set item look at the Mystic, in the account saves when the game starts (a backup is kept next to each). Some wings have no icon in the menus but show in game."
            )),
        ),
        // scripts/cosmetics.py unlock-other: the other console editions' cosmetics that the data
        // already holds (assets/cosmetics/diablo3.json, other_platforms).
        checkbox(
            state.rtl,
            "unlock_other_platforms",
            &tr(lang, "Unlock cosmetics of other platform editions"),
            state.store.flag("unlock_other_platforms"),
            Some(&hint(
                "A pet, wings, a portrait frame and a six-piece armor look at the Mystic from other console editions of the game: their data is already in your copy but nothing in it hands them out. Added to the account saves when the game starts (a backup is kept next to each)."
            )),
        ),
        players_section(state, lang),
        checkbox(
            state.rtl,
            "lan_play",
            &tr(lang, "LAN play (experimental)"),
            state.store.flag("lan_play"),
            Some(&hint(LAN_PLAY_NOTE)),
        ),
        online_rows(state, lang),
        section(state.rtl, &tr(lang, "Language")),
        row(
            state.rtl,
            &tr(lang, "Game language"),
            select_pairs("language", &language_pairs, &shown_language),
            Some(&hint(LANGUAGE_NOTE)),
        ),
        mystic_rows(state, lang),
        // No other patches or audio settings here: Diablo III keeps its volume in its own options, and
        // its render resolution patches follow the Graphics page.
    ];
    // The cheats ("Cheat: ..." patches), closed at first, one check box each.
    let cheats: Vec<&PatchMeta> = state
        .patches
        .selectable
        .iter()
        .filter(|m| m.name.starts_with(CHEAT_PREFIX))
        .collect();
    if !cheats.is_empty() {
        let open = state.open_sections.contains(&CHEATS);
        page = page.push(section_fold(state.rtl, &tr(lang, "Cheats"), open, CHEATS));
        if open {
            page = page.push(
                text(tr(lang, CHEATS_HINT))
                    .size(12)
                    .style(theme::text_muted),
            );
            for meta in cheats {
                let name = meta.name.clone();
                let label = tr(lang, name.strip_prefix(CHEAT_PREFIX).unwrap_or(&name));
                let checked = state.patches.chosen.contains(&name);
                page = page.push(toggle_row(
                    state.rtl,
                    &label,
                    checked,
                    Some(move |on| Message::PatchToggled(name.clone(), on)),
                    None,
                ));
            }
        }
    }
    page.spacing(2).into()
}

/// The folding section of the Game page with the cheats (`State::open_sections`).
pub const CHEATS: &str = "game_cheats";

/// The line under the Cheats heading; the translation tables key on this text.
const CHEATS_HINT: &str = "Changes the game. Seasonal heroes keep them in their saves.";

/// The note under the first offline event; the translation tables key on this text.
const OFFLINE_EVENTS_HINT: &str =
    "They need a season: Altar of Rites from Season 28, Visions of Enmity from 29.";

/// The note under the offline season row; the translation tables key on this text.
const OFFLINE_SEASON_HINT: &str = "Seasonal heroes offline: the season the game runs. Takes effect on the next start. Off: no season.";

/// One entry of the offline season drop-down: a season number, or None for Off. The shown text is
/// translated; the number is what picking it selects.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct SeasonChoice {
    pub number: Option<String>,
    label: String,
}

impl std::fmt::Display for SeasonChoice {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.label)
    }
}

/// The season numbers of the patch names "Offline Seasons - Season N", in file order.
fn season_numbers<'a>(names: impl Iterator<Item = &'a str>) -> Vec<String> {
    names
        .filter_map(|name| name.strip_prefix(SEASON_PREFIX))
        .map(str::to_string)
        .collect()
}

/// The drop-down entries: Off, then one per season.
fn season_choices(numbers: &[String], lang: &str) -> Vec<SeasonChoice> {
    let mut choices = vec![SeasonChoice {
        number: None,
        label: tr(lang, "Off"),
    }];
    choices.extend(numbers.iter().map(|n| SeasonChoice {
        number: Some(n.clone()),
        label: format!("{} {n}", tr(lang, "Season")),
    }));
    choices
}

/// Ticks the season patch `number` and unticks every other one (None ticks none: at most one
/// season is on).
fn pick_season(chosen: &mut BTreeSet<String>, number: Option<&str>) {
    chosen.retain(|name| !name.starts_with(SEASON_PREFIX));
    if let Some(n) = number {
        chosen.insert(format!("{SEASON_PREFIX}{n}"));
    }
}

/// The Offline season drop-down: Off, or one of the season patches (at most one is ticked).
fn season_row(state: &State) -> Element<'_, Message> {
    let lang = state.lang.as_str();
    let numbers = season_numbers(state.patches.selectable.iter().map(|m| m.name.as_str()));
    let choices = season_choices(&numbers, lang);
    let current = state
        .patches
        .chosen
        .iter()
        .find_map(|n| n.strip_prefix(SEASON_PREFIX))
        .and_then(|n| {
            choices
                .iter()
                .find(|c| c.number.as_deref() == Some(n))
                .cloned()
        })
        .or_else(|| choices.first().cloned());
    let list = pick_list(choices, current, Message::SeasonPicked)
        .text_size(SELECT_TEXT)
        .style(theme::pick_list_dark);
    row(
        state.rtl,
        &tr(lang, "Offline season"),
        min_width(SELECT_MIN, list).into(),
        Some(&tr(lang, OFFLINE_SEASON_HINT)),
    )
}

/// The Seasons tab: the offline season, how its events follow it, the 15 day rotation and, in
/// Manual mode, one check box per event.
/// The folding section of the Seasons page (`State::open_sections`).
pub const SEASON_DETAILS: &str = "season_details";

pub fn seasons_view(state: &State) -> Element<'_, Message> {
    let lang = state.lang.as_str();
    let any = state
        .patches
        .selectable
        .iter()
        .any(|m| m.name.starts_with(SEASON_PREFIX) || m.name.starts_with(EVENT_PREFIX));
    if !any {
        return text(tr(lang, "No offline seasons for this game."))
            .style(theme::text_muted)
            .into();
    }
    let mut page = column![];
    let seasons = state
        .patches
        .selectable
        .iter()
        .any(|m| m.name.starts_with(SEASON_PREFIX));
    // The offline season in view; the rest under Details, closed at first.
    if seasons {
        page = page
            .push(section(state.rtl, &tr(lang, "Offline seasons")))
            .push(season_row(state));
    }
    let open = state.open_sections.contains(&SEASON_DETAILS);
    page = page.push(section_fold(
        state.rtl,
        &tr(lang, "Details"),
        open,
        SEASON_DETAILS,
    ));
    if !open {
        return page.spacing(2).into();
    }
    if seasons {
        page = page
            .push(mode_row(state))
            .push(rotate_row(state))
            .push(length_row(state));
    }
    // The offline community events ("Event: ..." patches), one check box each, when the player
    // picks them: the other modes choose them with the season.
    let manual = SeasonMode::from_key(&state.store.text("season_mode")) == SeasonMode::Manual
        || !state
            .patches
            .selectable
            .iter()
            .any(|m| m.name.starts_with(SEASON_PREFIX));
    let events: Vec<&PatchMeta> = state
        .patches
        .selectable
        .iter()
        .filter(|m| m.name.starts_with(EVENT_PREFIX) && m.name != TRISTRAM_PATCH)
        .filter(|_| manual)
        .collect();
    if !events.is_empty() {
        page = page.push(section(state.rtl, &tr(lang, "Offline events")));
        for (i, meta) in events.iter().enumerate() {
            let name = meta.name.clone();
            let label = name.strip_prefix(EVENT_PREFIX).unwrap_or(&name).to_string();
            let checked = state.patches.chosen.contains(&name);
            let hint = (i == 0).then(|| tr(lang, OFFLINE_EVENTS_HINT));
            page = page.push(toggle_row(
                state.rtl,
                &label,
                checked,
                Some(move |on| Message::PatchToggled(name.clone(), on)),
                hint.as_deref(),
            ));
        }
    }
    // The anniversary event is no season's: its own check box and the days it is open.
    if state
        .patches
        .selectable
        .iter()
        .any(|m| m.name == TRISTRAM_PATCH)
    {
        page = page
            .push(section(state.rtl, &tr(lang, "The Darkening of Tristram")))
            .push(checkbox(
                state.rtl,
                "tristram_on",
                &tr(lang, "Open the portal to Old Tristram"),
                state.store.flag("tristram_on"),
                Some(&tr(lang, TRISTRAM_HINT)),
            ))
            .push(date_row(state, "tristram_start", "First day", None))
            .push(date_row(
                state,
                "tristram_end",
                "Last day",
                Some(tristram_status(state)),
            ));
    }
    page.spacing(2).into()
}

/// The note under the Tristram check box; the translation tables key on this text.
const TRISTRAM_HINT: &str = "Diablo 1's dungeon, by the Old Ruins of Tristram (Adventure Mode). Only between the days below.";

const TRISTRAM_DATE_NOTE: &str = "Year-month-day, like 2027-01-03. Empty: no limit.";

/// The Online play check box and, while it is on, the server and name boxes. A missing or
/// unusable value is said in the box's note; typing is never refused.
fn online_rows<'a>(state: &'a State, lang: &str) -> Element<'a, Message> {
    let on = state.store.flag("online_play");
    let mut rows = column![checkbox(
        state.rtl,
        "online_play",
        &tr(lang, ONLINE_PLAY),
        on,
        Some(&tr(lang, ONLINE_PLAY_NOTE)),
    )];
    if !on {
        return rows.into();
    }
    let server = state.store.text("online_server");
    let name = state.store.text("online_name");
    let name_problem = match name.trim() {
        "" => Some(ONLINE_MISSING),
        name if !online_name_ok(name) => Some(ONLINE_NAME_BAD),
        _ => None,
    };
    let server_problem = server.trim().is_empty().then_some(ONLINE_MISSING);
    for (key, value, label, placeholder, note, problem) in [
        (
            "online_server",
            server,
            ONLINE_SERVER,
            "d3.example.net",
            ONLINE_SERVER_NOTE,
            server_problem,
        ),
        (
            "online_name",
            name,
            ONLINE_NAME,
            "Nephalem",
            ONLINE_NAME_NOTE,
            name_problem,
        ),
    ] {
        let note = match problem {
            Some(problem) => format!("{} {}", tr(lang, note), tr(lang, problem)),
            None => tr(lang, note),
        };
        rows = rows.push(row(
            state.rtl,
            &tr(lang, label),
            text_input(placeholder, &value)
                .on_input(move |text| Message::Set(key.to_string(), Value::String(text)))
                .padding([6, 10])
                .width(SELECT_MIN)
                .style(theme::text_input_dark)
                .into(),
            Some(&note),
        ));
    }
    rows.spacing(2).into()
}

/// A `YYYY-MM-DD` box of the Tristram dates.
fn date_row<'a>(
    state: &'a State,
    key: &'static str,
    label: &str,
    status: Option<String>,
) -> Element<'a, Message> {
    let lang = state.lang.as_str();
    let note = match status {
        Some(status) => format!("{} {status}", tr(lang, TRISTRAM_DATE_NOTE)),
        None => tr(lang, TRISTRAM_DATE_NOTE),
    };
    row(
        state.rtl,
        &tr(lang, label),
        text_input("YYYY-MM-DD", &state.store.text(key))
            .on_input(move |date| Message::Set(key.to_string(), Value::String(date)))
            .padding([6, 10])
            .width(SELECT_MIN)
            .style(theme::text_input_dark)
            .into(),
        Some(&note),
    )
}

/// What the dates say about today, in words.
fn tristram_status(state: &State) -> String {
    let lang = state.lang.as_str();
    if !state.store.flag("tristram_on") {
        return tr(lang, "The portal is off.");
    }
    match event_window(
        &state.store.text("tristram_start"),
        &state.store.text("tristram_end"),
        today(),
    ) {
        Window::Open => tr(lang, "Open today."),
        Window::Closed => tr(lang, "Closed today: it is outside these days."),
        Window::Invalid => tr(lang, "A date is not year-month-day: the portal stays off."),
    }
}

/// Picks the offline season: unticks every season patch, then ticks the chosen one. With the
/// rotation on, the picked season is where it starts again.
pub fn season_picked(state: &mut State, choice: &SeasonChoice) {
    pick_season(&mut state.patches.chosen, choice.number.as_deref());
    if let Some(number) = choice.number.as_deref() {
        if state.store.flag("season_rotate") {
            start_rotation(state, number);
        }
    }
    apply_season_rules(state);
}

/// The note under the season mode row; the translation tables key on this text.
const SEASON_MODE_HINT: &str = "Which events run with the season.";

/// The note under the rotation row; the translation tables key on this text.
const SEASON_ROTATE_HINT: &str =
    "Moves on to the next season when this one ends. Past heroes stay.";

/// The note under the season length row; the translation tables key on this text.
const SEASON_LENGTH_HINT: &str = "Blizzard's seasons lasted about 3 months.";

/// One entry of the season length drop-down.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct LengthChoice {
    pub days: i64,
    label: String,
}

impl std::fmt::Display for LengthChoice {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.label)
    }
}

fn length_choices(lang: &str) -> Vec<LengthChoice> {
    ROTATION_LENGTHS
        .into_iter()
        .zip(["15 days", "30 days", "60 days", "90 days (about 3 months)"])
        .map(|(days, label)| LengthChoice {
            days,
            label: tr(lang, label),
        })
        .collect()
}

/// The season length drop-down of the rotation.
fn length_row(state: &State) -> Element<'_, Message> {
    let lang = state.lang.as_str();
    let choices = length_choices(lang);
    let days = rotation_days(&state.store.text("season_rotate_days"));
    let current = choices.iter().find(|c| c.days == days).cloned();
    let list = pick_list(choices, current, Message::SeasonLengthPicked)
        .text_size(SELECT_TEXT)
        .style(theme::pick_list_dark);
    row(
        state.rtl,
        &tr(lang, "Season length"),
        min_width(SELECT_MIN, list).into(),
        Some(&tr(lang, SEASON_LENGTH_HINT)),
    )
}

/// One entry of the season mode drop-down.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ModeChoice {
    pub mode: SeasonMode,
    label: String,
}

impl std::fmt::Display for ModeChoice {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.label)
    }
}

fn mode_choices(lang: &str) -> Vec<ModeChoice> {
    [
        (SeasonMode::Manual, "Manual: I tick the events"),
        (SeasonMode::WithEvents, "Season with its events"),
        (SeasonMode::Full, "Full season: all events"),
    ]
    .into_iter()
    .map(|(mode, label)| ModeChoice {
        mode,
        label: tr(lang, label),
    })
    .collect()
}

/// The season mode drop-down.
fn mode_row(state: &State) -> Element<'_, Message> {
    let lang = state.lang.as_str();
    let choices = mode_choices(lang);
    let mode = SeasonMode::from_key(&state.store.text("season_mode"));
    let current = choices.iter().find(|c| c.mode == mode).cloned();
    let list = pick_list(choices, current, Message::SeasonModePicked)
        .text_size(SELECT_TEXT)
        .style(theme::pick_list_dark);
    row(
        state.rtl,
        &tr(lang, "Season events"),
        min_width(SELECT_MIN, list).into(),
        Some(&tr(lang, SEASON_MODE_HINT)),
    )
}

/// The rotation check box, with the day it is on under it.
fn rotate_row(state: &State) -> Element<'_, Message> {
    let lang = state.lang.as_str();
    let on = state.store.flag("season_rotate");
    let check = toggle_row(
        state.rtl,
        &tr(lang, "Rotate the season"),
        on,
        Some(Message::SeasonRotateToggled),
        Some(&tr(lang, SEASON_ROTATE_HINT)),
    );
    let started = parse_rotation(&state.store.text("season_rotate_start"));
    let days = rotation_days(&state.store.text("season_rotate_days"));
    match (on, started) {
        (true, Some((_, start))) => {
            let now = state
                .patches
                .chosen
                .iter()
                .find_map(|n| n.strip_prefix(SEASON_PREFIX))
                .unwrap_or("?");
            column![
                check,
                text(format!(
                    "{} {now}: {} {}",
                    tr(lang, "Now: Season"),
                    days_left(start, today(), days),
                    tr(lang, "days left")
                ))
                .size(13)
                .style(theme::text_muted)
            ]
            .spacing(2)
            .into()
        }
        _ => check,
    }
}

/// The saved rotation start: "<first season>:<day>".
pub fn parse_rotation(saved: &str) -> Option<(u32, i64)> {
    let (season, day) = saved.split_once(':')?;
    Some((season.parse().ok()?, day.parse().ok()?))
}

/// The ticked season number.
pub fn current_season(chosen: &BTreeSet<String>) -> Option<u32> {
    chosen
        .iter()
        .find_map(|n| n.strip_prefix(SEASON_PREFIX))
        .and_then(|n| n.parse().ok())
}

/// The rotation starts today at `first`.
fn start_rotation(state: &mut State, first: &str) {
    state.store.set(
        "season_rotate_start",
        Value::String(format!("{first}:{}", today())),
    );
}

/// Picks the season mode.
pub fn season_mode_picked(state: &mut State, choice: &ModeChoice) {
    state
        .store
        .set("season_mode", Value::String(choice.mode.key().to_string()));
    apply_season_rules(state);
}

/// Picks the season length. With the rotation on, today's season (under the old length) stays and
/// becomes the new start, so the new length counts from today: a longer length never moves the
/// season back to an earlier one, and a shorter one never skips ahead.
pub fn season_length_picked(state: &mut State, choice: &LengthChoice) {
    apply_season_rules(state);
    state
        .store
        .set("season_rotate_days", Value::from(choice.days));
    if state.store.flag("season_rotate") {
        if let Some(now) = current_season(&state.patches.chosen) {
            start_rotation(state, &now.to_string());
        }
    }
    apply_season_rules(state);
}

/// Switches the season rotation on (starting today at the ticked season, or at the first one) or off.
pub fn season_rotate_toggled(state: &mut State, on: bool) {
    state.store.set("season_rotate", Value::Bool(on));
    if on {
        let numbers = sorted_season_numbers(state);
        let first = current_season(&state.patches.chosen)
            .or_else(|| numbers.first().copied())
            .map(|n| n.to_string());
        if let Some(first) = first {
            pick_season(&mut state.patches.chosen, Some(&first));
            start_rotation(state, &first);
        }
    }
    apply_season_rules(state);
}

fn sorted_season_numbers(state: &State) -> Vec<u32> {
    let mut numbers: Vec<u32> =
        season_numbers(state.patches.selectable.iter().map(|m| m.name.as_str()))
            .iter()
            .filter_map(|n| n.parse().ok())
            .collect();
    numbers.sort_unstable();
    numbers.dedup();
    numbers
}

/// The season rules on the ticked patches: the rotation's season for today, then the events the
/// season mode asks for. Run when the page is shown, on every season change and at PLAY.
pub fn apply_season_rules(state: &mut State) {
    if state.patches.title_id.is_none() {
        return;
    }
    if state.store.flag("season_rotate") {
        if let Some((first, start)) = parse_rotation(&state.store.text("season_rotate_start")) {
            let numbers = sorted_season_numbers(state);
            let days = rotation_days(&state.store.text("season_rotate_days"));
            if let Some(number) = rotated_season(&numbers, first, start, today(), days) {
                pick_season(&mut state.patches.chosen, Some(&number.to_string()));
            }
        }
    }
    let available: BTreeSet<String> = state
        .patches
        .selectable
        .iter()
        .map(|m| m.name.clone())
        .collect();
    let mode = SeasonMode::from_key(&state.store.text("season_mode"));
    let season = current_season(&state.patches.chosen);
    apply_mode(&mut state.patches.chosen, &available, mode, season);
    // The Darkening of Tristram: on only while today is inside its own dates.
    apply_tristram(
        &mut state.patches.chosen,
        &available,
        state.store.flag("tristram_on"),
        &state.store.text("tristram_start"),
        &state.store.text("tristram_end"),
        today(),
    );
    store_game_patches(state);
}

/// Whether a backup holding the saves of `titles` belongs to another game than `current`. The
/// releases of one game (Diablo III's US, Brazilian, European... title IDs) share their saves.
pub fn backup_is_for_another_game(current: &str, titles: &BTreeSet<String>) -> bool {
    let current_game = game_profile(Some(current), None);
    let same = |title: &str| {
        title == current
            || current_game.is_some_and(|game| game_profile(Some(title), None) == Some(game))
    };
    !titles.is_empty() && !titles.iter().any(|t| same(t))
}

// The system language codes and the pack each one needs, in run.py's fallback order.
use crate::core::trophies::LANGUAGE_PACKS;

/// The Game language list: only the languages whose pack the game (or its update) folder has,
/// all of them while no folder is set; and the one run.py will use when the saved choice has
/// no pack there.
pub fn game_languages(state: &State, chosen: &str, lang: &str) -> (Vec<(String, String)>, String) {
    let folders: Vec<PathBuf> = ["game_dir", "update_dir"]
        .iter()
        .map(|key| state.store.text(key))
        .filter(|dir| !dir.is_empty())
        .map(|dir| PathBuf::from(dir).join("CPKs"))
        .collect();
    let has = |pack: &str| {
        folders
            .iter()
            .any(|cpks| cpks.join(format!("{pack}_Common.cpk")).is_file())
    };
    let available: Vec<&str> = LANGUAGE_PACKS
        .iter()
        .filter(|(_, pack)| has(pack))
        .map(|(code, _)| *code)
        .collect();
    let pairs: Vec<(String, String)> = choice_pairs(LANGUAGES, lang)
        .into_iter()
        .filter(|(code, _)| available.is_empty() || available.contains(&code.as_str()))
        .collect();
    let shown = if available.is_empty() || available.contains(&chosen) {
        chosen.to_string()
    } else {
        available[0].to_string()
    };
    (pairs, shown)
}

// --- SanctuaryPort: install from PKG ---

/// The state of a PKG install, shared between its thread and the view.
#[derive(Debug, Default)]
pub struct PkgStatus {
    pub running: bool,
    /// What the row shows: the file and percent, or the result.
    pub text: String,
    /// The game folder an install wrote; the next tick sets it as the game folder.
    pub installed_game: Option<std::path::PathBuf>,
    /// The update folder an install wrote; the next tick sets it as the update folder.
    pub installed_update: Option<std::path::PathBuf>,
}

/// Where PKGs install: `~/Games/PS4` (the game in `<TITLE_ID>`, add-ons in `addcont/`).
/// Windows has no `HOME`: the user folder. (Before, the path stayed relative and the add-ons
/// landed in the launcher's own folder; run.py still looks there, GitHub #13.)
pub fn pkg_games_dir() -> std::path::PathBuf {
    std::env::var_os("HOME")
        .filter(|home| !home.is_empty())
        .or_else(|| std::env::var_os("USERPROFILE").filter(|home| !home.is_empty()))
        .map(std::path::PathBuf::from)
        .unwrap_or_default()
        .join("Games")
        .join("PS4")
}

/// Where the next PKG install puts games and add-ons (GitHub #87): the PKG install folder if one
/// is chosen, else the home folder's for games and beside the game folder for add-ons.
pub fn pkg_install_dirs(state: &State) -> (PathBuf, PathBuf) {
    let game = PathBuf::from(state.store.text("game_dir"));
    crate::core::pkg_install::install_dirs(
        &state.store.text("pkg_dir"),
        Some(&game),
        &pkg_games_dir(),
    )
}

/// Installs `files` one after the other in a thread: games first, then add-ons.
pub fn start_pkg_install(state: &mut State, files: Vec<std::path::PathBuf>) {
    use crate::core::pkg_install;
    if files.is_empty() {
        return;
    }
    let status = state.pkg_install.clone();
    if let Ok(mut s) = status.lock() {
        if s.running {
            return;
        }
        s.running = true;
        s.text = tr(&state.lang, "Reading the PKG files…");
    }
    let lang = state.lang.clone();
    let current_version = state.installation.info().map(|info| info.version.clone());
    let chosen = state.store.text("pkg_dir");
    let current_game = state.store.text("game_dir");
    std::thread::spawn(move || {
        let mut jobs: Vec<_> = files
            .into_iter()
            .filter_map(|f| pkg_install::read_info(&f).ok().map(|i| (f, i)))
            .collect();
        // The game first, then its update, then the add-ons.
        jobs.sort_by_key(|(_, info)| (!info.is_game(), info.is_patch()));
        let count = jobs.len();
        let mut result = Vec::new();
        let mut game_dir = None;
        let mut update_dir = None;
        let mut addons = false;
        for (n, (file, info)) in jobs.into_iter().enumerate() {
            // GitHub #87: add-ons beside the game just installed, else the game folder set.
            let game_folder = game_dir
                .clone()
                .unwrap_or_else(|| PathBuf::from(&current_game));
            let (games, addcont) =
                pkg_install::install_dirs(&chosen, Some(&game_folder), &pkg_games_dir());
            let target = pkg_install::target_in(&info, &games, &addcont);
            let name = info.content_id.clone();
            let shared = status.clone();
            let mut progress = |done: u64, total: u64, current: &str| {
                if let Ok(mut s) = shared.lock() {
                    let percent = (done * 100).checked_div(total).unwrap_or(100);
                    s.text = format!("{}/{count} · {name} · {percent}% · {current}", n + 1);
                }
                true
            };
            match pkg_install::install(&file, &target, &mut progress) {
                Ok(_) => {
                    if info.is_patch() {
                        update_dir = Some(target.clone());
                    } else if info.is_game() {
                        game_dir = Some(target.clone());
                    } else {
                        addons = true;
                    }
                    result.push(format!("✓ {name}"));
                }
                Err(e) => result.push(format!("✗ {name}: {e}")),
            }
        }
        if let Ok(mut s) = status.lock() {
            s.running = false;
            s.installed_game = game_dir.clone();
            s.installed_update = update_dir.clone();
            s.text = format!("{} {}", tr(&lang, "Install finished:"), result.join("  "));
            // GitHub #28: add-ons on a game below the update that mounts them.
            let version = update_dir
                .as_ref()
                .or(game_dir.as_ref())
                .and_then(|dir| {
                    crate::core::game::GameFolder::read(dir)
                        .app_version()
                        .map(str::to_string)
                })
                .or(current_version);
            if let Some(version) =
                version.filter(|v| addons && crate::core::game::addons_need_update(v))
            {
                let need = crate::core::game::ADDON_MIN_VERSION.trim_start_matches('0');
                s.text.push('\n');
                s.text.push_str(&tr_fmt(
                    &lang,
                    "Add-ons need the game's update {} or later (this game is {}): install the update PKG too.",
                    &[need, &version],
                ));
            }
        }
    });
}

fn install_section(state: &State) -> Element<'_, Message> {
    let lang = state.lang.as_str();
    column![
        section(state.rtl, &tr(lang, "Installation")),
        install_row(state, &tr(lang, "Game and add-ons")),
    ]
    .spacing(2)
    .into()
}

/// The Install from PKG row (also on the first start's Folders step), named `label`.
pub fn install_row<'a>(state: &'a State, label: &str) -> Element<'a, Message> {
    let lang = state.lang.as_str();
    let (running, text) = state
        .pkg_install
        .lock()
        .map(|s| (s.running, s.text.clone()))
        .unwrap_or_default();
    let mut button = iced::widget::button(iced::widget::text(tr(lang, "Install from PKG…")))
        .style(theme::button_flat);
    // GitHub #87: the folder the PKGs install into (games, and add-ons in its addcont), e.g. on
    // another drive; the note below says where they go.
    let mut folder = iced::widget::button(iced::widget::text(tr(lang, "Install folder…")))
        .style(theme::button_flat);
    let chosen = !state.store.text("pkg_dir").is_empty();
    let mut default = iced::widget::button(iced::widget::text(tr(lang, "Default folder")))
        .style(theme::button_flat);
    if !running {
        button = button.on_press(Message::InstallPkg);
        folder = folder.on_press(Message::Browse("pkg_dir".into()));
        default = default.on_press(Message::Browsed("pkg_dir".into(), Some(PathBuf::new())));
    }
    let mut controls = layout![button, folder].spacing(6).align_y(Center);
    if chosen {
        controls = controls.push(default);
    }
    let note = if text.is_empty() {
        let (games, addcont) = pkg_install_dirs(state);
        let mut note = tr_fmt(
            lang,
            "Your own game and add-on PKG files: games are installed into {} (the game folder is set) and add-ons into {}.",
            &[&games.display().to_string(), &addcont.display().to_string()],
        );
        // GitHub #133: the Necromancer is an add-on; without its PKG the class stays locked.
        if state.installation.info().is_some()
            && state.installation.patchable()
            && !state.home.addons
        {
            note.push('\n');
            note.push_str(&tr(lang, NO_ADDONS_NOTE));
        }
        note
    } else {
        text
    };
    row(state.rtl, label, controls.into(), Some(&note))
}

#[cfg(test)]
mod season_tests {
    use super::*;

    #[test]
    fn the_drop_down_lists_off_then_the_seasons_of_the_patch_file() {
        let names = [
            "Offline Seasons",
            "Offline Seasons - Season 14",
            "Event: Pandemonium",
            "Offline Seasons - Season 30",
        ];
        let numbers = season_numbers(names.into_iter());
        assert_eq!(numbers, ["14", "30"]);
        let choices = season_choices(&numbers, "en");
        let shown: Vec<String> = choices.iter().map(ToString::to_string).collect();
        assert_eq!(shown, ["Off", "Season 14", "Season 30"]);
        assert_eq!(choices[0].number, None);
        assert_eq!(choices[2].number.as_deref(), Some("30"));
    }

    #[test]
    fn the_steps_of_a_cheat_share_its_stem() {
        assert_eq!(
            cheat_step_stem("Cheat: Monster density x2"),
            Some("Monster density")
        );
        assert_eq!(
            cheat_step_stem("Cheat: Monster density x10"),
            Some("Monster density")
        );
        assert_eq!(cheat_step_stem("Cheat: Movement speed +25%"), None);
        assert_eq!(cheat_step_stem("Cheat: Auto pickup"), None);
        assert_eq!(cheat_step_stem("Monster density x2"), None);
    }

    #[test]
    fn picking_a_season_keeps_exactly_one_season_and_leaves_the_other_patches() {
        let mut chosen: BTreeSet<String> = [
            "Event: Pandemonium",
            "Offline Seasons - Season 14",
            "Offline: no sign-in warning",
        ]
        .into_iter()
        .map(String::from)
        .collect();
        pick_season(&mut chosen, Some("30"));
        assert!(chosen.contains("Offline Seasons - Season 30"));
        assert!(!chosen.contains("Offline Seasons - Season 14"));
        assert!(
            chosen.contains("Event: Pandemonium") && chosen.contains("Offline: no sign-in warning")
        );
        pick_season(&mut chosen, None);
        assert!(!chosen.iter().any(|n| n.starts_with(SEASON_PREFIX)));
        assert_eq!(chosen.len(), 2);
    }
}
