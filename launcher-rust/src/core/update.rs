//! The launcher updating itself: the zip on Windows, the AppImage on Linux, checked against the
//! checksum the release publishes.

use std::fs;
use std::io::{self, Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::Mutex;
use std::time::{Duration, Instant};

use indexmap::IndexMap;
use sha2::{Digest, Sha256};
use thiserror::Error;

use crate::core::platform::{self, Exec};
pub use crate::core::release::version_tuple;
use crate::core::release::{self, ReleaseId};

pub const RELEASES_API: &str =
    "https://api.github.com/repos/CaduGimenes/SanctuaryPort/releases?per_page=100";
pub const RELEASES_PAGE: &str = "https://github.com/CaduGimenes/SanctuaryPort/releases/latest";
const USER_AGENT: &str = "sanctuaryport-launcher";
const CHUNK: usize = 1 << 20;

#[derive(Debug, Error)]
pub enum UpdateError {
    #[error(transparent)]
    Io(#[from] io::Error),
    #[error("{0}")]
    Http(String),
    #[error("{0}")]
    Json(String),
    #[error("{0}")]
    BadChecksum(String),
}

fn http_error(error: ureq::Error) -> UpdateError {
    UpdateError::Http(error.to_string())
}

/// A GET with the launcher's user agent. `global` bounds the whole request; without it only
/// connecting and the wait for the response are bounded (a download may take a while).
fn get(
    url: &str,
    accept: Option<&str>,
    global: Option<Duration>,
) -> Result<(Box<dyn Read>, Option<u64>), UpdateError> {
    let mut config = ureq::Agent::config_builder();
    config = match global {
        Some(limit) => config.timeout_global(Some(limit)),
        None => config
            .timeout_connect(Some(Duration::from_secs(60)))
            .timeout_recv_response(Some(Duration::from_secs(60))),
    };
    let agent: ureq::Agent = config.build().into();
    let mut request = agent.get(url).header("User-Agent", USER_AGENT);
    if let Some(accept) = accept {
        request = request.header("Accept", accept);
    }
    let response = request.call().map_err(http_error)?;
    let body = response.into_body();
    let total = body.content_length();
    Ok((Box::new(body.into_reader()), total))
}

/// How long a fetched release list answers checks without asking GitHub again. GitHub lets a
/// machine ask 60 times an hour without an account; repeated presses used up that budget and
/// then read "http status 403" (#105).
pub const LIST_FRESH: Duration = Duration::from_secs(5 * 60);

/// The start of a check's error when GitHub refused it for its rate limit; the minutes to wait
/// follow. The window turns it into a translated sentence ([`rate_limited_minutes`]).
pub const RATE_LIMITED: &str = "rate-limited:";

/// The minutes to wait in a [`RATE_LIMITED`] error.
pub fn rate_limited_minutes(error: &str) -> Option<u64> {
    error.strip_prefix(RATE_LIMITED)?.trim().parse().ok()
}

fn rate_limited(wait: Duration) -> UpdateError {
    let minutes = wait.as_secs().div_ceil(60).max(1);
    UpdateError::Http(format!("{RATE_LIMITED}{minutes}"))
}

/// What one ask for the release list brought back.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Fetched {
    /// The list, and its `ETag` for the next ask.
    List { text: String, etag: Option<String> },
    /// 304: the list sent with `If-None-Match` has not changed (GitHub does not count it).
    NotModified,
    /// 403 or 429 with GitHub's rate-limit headers: ask again after `wait`.
    Limited { wait: Duration },
}

/// How long GitHub asks to wait, from the headers of a 403 or 429: `Retry-After` (seconds),
/// else `X-RateLimit-Reset` (Unix time) when `X-RateLimit-Remaining` is 0. None when the
/// refusal is not a rate limit. `now` is the Unix time in seconds.
pub fn limit_wait(header: impl Fn(&str) -> Option<String>, now: u64) -> Option<Duration> {
    if let Some(seconds) = header("retry-after").and_then(|v| v.trim().parse::<u64>().ok()) {
        return Some(Duration::from_secs(seconds.max(1)));
    }
    if header("x-ratelimit-remaining").as_deref().map(str::trim) != Some("0") {
        return None;
    }
    let reset = header("x-ratelimit-reset").and_then(|v| v.trim().parse::<u64>().ok());
    // No reset time: GitHub's window is an hour at most.
    let seconds = reset.map_or(3600, |reset| reset.saturating_sub(now));
    Some(Duration::from_secs(seconds.clamp(1, 3600)))
}

/// One GET of the list at `api` (Accept `application/vnd.github+json`, global timeout 15 s),
/// sent with `If-None-Match: etag` when one is known.
pub fn fetch_list(api: &str, etag: Option<&str>) -> Result<Fetched, UpdateError> {
    let agent: ureq::Agent = ureq::Agent::config_builder()
        .timeout_global(Some(Duration::from_secs(15)))
        .http_status_as_error(false)
        .build()
        .into();
    let mut request = agent
        .get(api)
        .header("User-Agent", USER_AGENT)
        .header("Accept", "application/vnd.github+json");
    if let Some(etag) = etag {
        request = request.header("If-None-Match", etag);
    }
    let response = request.call().map_err(http_error)?;
    let status = response.status().as_u16();
    let header = |name: &str| {
        response
            .headers()
            .get(name)
            .and_then(|v| v.to_str().ok())
            .map(str::to_string)
    };
    match status {
        200..=299 => {
            let etag = header("etag");
            let mut text = String::new();
            response
                .into_body()
                .into_reader()
                .read_to_string(&mut text)?;
            Ok(Fetched::List { text, etag })
        }
        304 => Ok(Fetched::NotModified),
        403 | 429 => {
            let now = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map_or(0, |d| d.as_secs());
            match limit_wait(header, now) {
                Some(wait) => Ok(Fetched::Limited { wait }),
                None => Err(UpdateError::Http(format!("http status {status}"))),
            }
        }
        _ => Err(UpdateError::Http(format!("http status {status}"))),
    }
}

/// The last release list GitHub sent, kept so repeated checks do not spend the rate limit:
/// within [`LIST_FRESH`] it answers alone; later it is asked again with its `ETag`; while
/// GitHub asks to wait, nothing is sent.
#[derive(Debug, Default)]
pub struct ReleaseCache {
    list: Option<Vec<release::Release>>,
    etag: Option<String>,
    fetched: Option<Instant>,
    blocked_until: Option<Instant>,
}

impl ReleaseCache {
    /// The release list at `now`: the kept one while fresh, else `fetch`'s (given the kept
    /// list's `ETag`), parsed by `parse`. A refusal for the rate limit answers with the kept
    /// list when there is one, else with a [`RATE_LIMITED`] error.
    pub fn list(
        &mut self,
        now: Instant,
        fetch: impl FnOnce(Option<&str>) -> Result<Fetched, UpdateError>,
        parse: impl FnOnce(&str) -> Result<Vec<release::Release>, UpdateError>,
    ) -> Result<Vec<release::Release>, UpdateError> {
        if let (Some(list), Some(at)) = (&self.list, self.fetched) {
            if now.saturating_duration_since(at) < LIST_FRESH {
                return Ok(list.clone());
            }
        }
        if let Some(until) = self.blocked_until.filter(|until| now < *until) {
            return match &self.list {
                Some(list) => Ok(list.clone()),
                None => Err(rate_limited(until - now)),
            };
        }
        let etag = self.list.as_ref().and(self.etag.as_deref());
        match fetch(etag)? {
            Fetched::List { text, etag } => {
                let list = parse(&text)?;
                self.list = Some(list.clone());
                self.etag = etag;
                self.fetched = Some(now);
                self.blocked_until = None;
                Ok(list)
            }
            Fetched::NotModified => match &self.list {
                Some(list) => {
                    self.fetched = Some(now);
                    self.blocked_until = None;
                    Ok(list.clone())
                }
                None => Err(UpdateError::Http("http status 304".to_string())),
            },
            Fetched::Limited { wait } => {
                self.blocked_until = Some(now + wait);
                match &self.list {
                    Some(list) => Ok(list.clone()),
                    None => Err(rate_limited(wait)),
                }
            }
        }
    }
}

/// The release list at `SANCTUARY_RELEASES_API` (a test server, to try an update before
/// publishing it), else GitHub's.
fn releases_api() -> String {
    std::env::var("SANCTUARY_RELEASES_API").unwrap_or_else(|_| RELEASES_API.to_string())
}

fn parse_list(text: &str, windows: bool) -> Result<Vec<release::Release>, UpdateError> {
    let json = serde_json::from_str(text).map_err(|e| UpdateError::Json(e.to_string()))?;
    release::parse_releases(&json, windows)
}

/// One uncached ask for the list, then `parse_releases`.
pub fn list_releases(windows: bool) -> Result<Vec<release::Release>, UpdateError> {
    ReleaseCache::default().list(
        Instant::now(),
        |etag| fetch_list(&releases_api(), etag),
        |text| parse_list(text, windows),
    )
}

/// The SHA-256 in a `<package>.sha256` file (`sha256sum` format).
pub fn parse_checksum(text: &str) -> Result<String, UpdateError> {
    match text.split_whitespace().next() {
        Some(word) if word.len() == 64 && word.bytes().all(|b| b.is_ascii_hexdigit()) => {
            Ok(word.to_ascii_lowercase())
        }
        _ => Err(UpdateError::BadChecksum(
            "the release has no valid checksum".to_string(),
        )),
    }
}

/// The SHA-256 the release publishes beside a package.
pub fn release_checksum(url: &str) -> Result<String, UpdateError> {
    let (reader, _) = get(
        &format!("{url}.sha256"),
        None,
        Some(Duration::from_secs(30)),
    )?;
    let mut bytes = Vec::new();
    reader.take(4096).read_to_end(&mut bytes)?;
    parse_checksum(&String::from_utf8_lossy(&bytes))
}

fn partial_path(target: &Path) -> PathBuf {
    let mut name = target.file_name().unwrap_or_default().to_os_string();
    name.push(".update");
    target.with_file_name(name)
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

/// Streams `source` into `partial` in 1 MiB chunks, reporting the percent when it changes, and
/// checks the digest. The caller removes `partial` on failure.
fn fetch_into(
    source: &mut dyn Read,
    total: Option<u64>,
    partial: &Path,
    expected: Option<&str>,
    progress: &mut dyn FnMut(u8),
) -> Result<(), UpdateError> {
    if let Some(parent) = partial.parent().filter(|p| !p.as_os_str().is_empty()) {
        fs::create_dir_all(parent)?;
    }
    let mut out = fs::File::create(partial)?;
    let mut digest = Sha256::new();
    let mut buffer = vec![0u8; CHUNK];
    let (mut done, mut shown) = (0u64, None);
    loop {
        let read = source.read(&mut buffer)?;
        if read == 0 {
            break;
        }
        out.write_all(&buffer[..read])?;
        digest.update(&buffer[..read]);
        done += read as u64;
        let percent = match total {
            Some(total) if total > 0 => (done.saturating_mul(100) / total).min(100) as u8,
            _ => 0,
        };
        if shown != Some(percent) {
            shown = Some(percent);
            progress(percent);
        }
    }
    out.sync_all()?;
    drop(out);
    if let Some(expected) = expected {
        if hex(&digest.finalize()) != expected.to_ascii_lowercase() {
            return Err(UpdateError::BadChecksum(
                "the download does not match the published checksum".to_string(),
            ));
        }
    }
    Ok(())
}

/// Saves `source` as `target` through a temp file beside it: the target is replaced only by a
/// complete download that matches `expected`.
fn download_from(
    source: &mut dyn Read,
    total: Option<u64>,
    target: &Path,
    expected: Option<&str>,
    progress: &mut dyn FnMut(u8),
) -> Result<(), UpdateError> {
    let partial = partial_path(target);
    let result = fetch_into(source, total, &partial, expected, progress)
        .and_then(|()| fs::rename(&partial, target).map_err(UpdateError::from));
    if result.is_err() {
        let _ = fs::remove_file(&partial);
    }
    result
}

/// Downloads `url` to `target`, checking `expected_sha256` when given.
pub fn download(
    url: &str,
    target: &Path,
    expected_sha256: Option<&str>,
    progress: &mut dyn FnMut(u8),
) -> Result<(), UpdateError> {
    let (mut reader, total) = get(url, None, None)?;
    download_from(&mut *reader, total, target, expected_sha256, progress)
}

/// Windows installs replace the folder; elsewhere only an AppImage can replace itself.
pub fn can_self_update(env: &dyn Fn(&str) -> Option<String>, windows: bool) -> bool {
    windows || env("APPIMAGE").is_some_and(|v| !v.is_empty())
}

pub fn update_dir() -> PathBuf {
    std::env::temp_dir().join("sanctuaryport-update")
}

/// Downloads the AppImage beside `target`, checks it against the release checksum and swaps it
/// in. The swap is a rename, so a running copy keeps its own file until it exits; nothing is
/// replaced when the download or the checksum fails.
pub fn replace_appimage(
    url: &str,
    target: &Path,
    progress: &mut dyn FnMut(u8),
) -> Result<(), UpdateError> {
    // Opened through a symlink, the file behind it is the one to replace.
    let target = fs::canonicalize(target).unwrap_or_else(|_| target.to_path_buf());
    let expected = release_checksum(url)?;
    let partial = partial_path(&target);
    let result = (|| {
        let (mut reader, total) = get(url, None, None)?;
        fetch_into(&mut *reader, total, &partial, Some(&expected), progress)?;
        platform::make_executable(&partial, Exec::Adding)?;
        fs::rename(&partial, &target)?;
        Ok(())
    })();
    if result.is_err() {
        let _ = fs::remove_file(&partial);
    }
    result
}

/// The environment for the new AppImage: the old mount's variables must not leak into it.
fn relaunch_environment(env: &IndexMap<String, String>) -> IndexMap<String, String> {
    let mut env = env.clone();
    let appdir = env.get("APPDIR").cloned().unwrap_or_default();
    for name in ["APPIMAGE", "APPDIR", "ARGV0", "OWD"] {
        env.shift_remove(name);
    }
    if let Some(paths) = env
        .get("LD_LIBRARY_PATH")
        .filter(|p| !appdir.is_empty() && !p.is_empty())
    {
        let kept: Vec<&str> = paths
            .split(':')
            .filter(|entry| !entry.is_empty() && !entry.starts_with(&appdir))
            .collect();
        if kept.is_empty() {
            env.shift_remove("LD_LIBRARY_PATH");
        } else {
            let joined = kept.join(":");
            env.insert("LD_LIBRARY_PATH".to_string(), joined);
        }
    }
    env
}

/// Starts the new AppImage apart from this one (its own process group on Unix).
pub fn relaunch_appimage(target: &Path, env: &IndexMap<String, String>) -> io::Result<()> {
    let mut command = Command::new(target);
    command
        .current_dir(target.parent().unwrap_or_else(|| Path::new(".")))
        .env_clear()
        .envs(relaunch_environment(env))
        .stdin(Stdio::null());
    #[cfg(unix)]
    {
        use std::os::unix::process::CommandExt;
        command.process_group(0);
    }
    command.spawn().map(drop)
}

/// Names the player owns: an update never copies them over, at any depth.
pub const USER_FILES: [&str; 13] = [
    "user",
    "out",
    "mods",
    "sanctuary.ini",
    "settings.json",
    "game_icon.ico",
    "mods.json",
    "mods_presets.json",
    "patches.json",
    "last_run.log",
    "last_run.jsonl",
    "gamecontrollerdb.txt",
    // Portable mode's data folder (#121).
    "SanctuaryPort-data",
];

fn is_user_file(name: &std::ffi::OsStr, windows: bool) -> bool {
    let name = name.to_string_lossy();
    USER_FILES.iter().any(|user| {
        if windows {
            name.eq_ignore_ascii_case(user)
        } else {
            name == *user
        }
    })
}

fn copy_tree(source: &Path, target: &Path) -> io::Result<()> {
    fs::create_dir_all(target)?;
    for entry in fs::read_dir(source)? {
        let entry = entry?;
        if is_user_file(&entry.file_name(), cfg!(windows)) {
            continue;
        }
        let (from, to) = (entry.path(), target.join(entry.file_name()));
        if from.is_dir() {
            copy_tree(&from, &to)?;
        } else {
            fs::copy(&from, &to)?;
        }
    }
    Ok(())
}

/// Copies the downloaded package over the installed one, keeping the
/// player's files and anything only the target has. A failed pass waits
/// through `pause` and starts over, up to `attempts` passes.
pub fn install_over(
    source: &Path,
    target: &Path,
    attempts: u32,
    pause: &mut dyn FnMut(),
) -> io::Result<()> {
    let mut pass = 1;
    loop {
        match copy_tree(source, target) {
            Ok(()) => return Ok(()),
            Err(error) if pass >= attempts => return Err(error),
            Err(_) => {
                pause();
                pass += 1;
            }
        }
    }
}

/// The file name of the packaged Windows launcher (ruling R47: a source tree is not packaged).
const PACKAGED_EXE: &str = "SanctuaryPort.exe";

/// The Python's `FROZEN`: whether this is the packaged launcher (ruling R47).
pub fn is_packaged() -> bool {
    std::env::current_exe().is_ok_and(|exe| {
        exe.file_name()
            .is_some_and(|name| name.to_string_lossy().eq_ignore_ascii_case(PACKAGED_EXE))
    })
}

/// Where an install of a release would go (Python `install_update`, before the download).
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum InstallTarget {
    /// The packaged Windows launcher: it replaces its own folder.
    WindowsPackage,
    /// A Windows source tree: nothing to replace, the release page is the way.
    WindowsSource,
    /// The AppImage's folder, and whether the launcher can write there.
    AppImage { folder: PathBuf, writable: bool },
    /// Neither: only the release page.
    Elsewhere,
}

/// Where the releases come from and where an install goes: GitHub and this machine, or a fake.
pub trait ReleaseHost: Send + Sync {
    /// The release this launcher is.
    fn installed(&self) -> ReleaseId;
    /// Where an install would go; asked at each Install, because the folder may change.
    fn target(&self) -> InstallTarget;
    /// Whether this install can replace itself (Windows, or an AppImage); read once.
    fn self_update(&self) -> bool;
    /// The releases of this system, newest first.
    fn list(&self) -> Result<Vec<release::Release>, String>;
    /// Downloads and installs `release`, reporting the percent done.
    fn install(
        &self,
        release: &release::Release,
        progress: &mut dyn FnMut(u8),
    ) -> Result<(), String>;
    /// Opens `url` in the browser; a failed open is ignored.
    fn open_page(&self, url: &str);
}

/// The releases on GitHub and this machine's install. `APPIMAGE` and the packaged
/// check are read once: the environment does not change while the program runs.
pub struct GitHubReleases {
    windows: bool,
    port_dir: PathBuf,
    appimage: Option<PathBuf>,
    packaged: bool,
    cache: Mutex<ReleaseCache>,
}

impl GitHubReleases {
    pub fn from_env(port_dir: &Path) -> GitHubReleases {
        let var = |key: &str| {
            std::env::var_os(key)
                .filter(|value| !value.is_empty())
                .map(PathBuf::from)
        };
        let windows = cfg!(windows);
        GitHubReleases {
            windows,
            port_dir: port_dir.to_path_buf(),
            appimage: if windows { None } else { var("APPIMAGE") },
            packaged: is_packaged(),
            cache: Mutex::new(ReleaseCache::default()),
        }
    }
}

impl ReleaseHost for GitHubReleases {
    fn installed(&self) -> ReleaseId {
        ReleaseId::this()
    }

    fn target(&self) -> InstallTarget {
        if self.windows {
            return if self.packaged {
                InstallTarget::WindowsPackage
            } else {
                InstallTarget::WindowsSource
            };
        }
        let Some(image) = &self.appimage else {
            return InstallTarget::Elsewhere;
        };
        let real = fs::canonicalize(image).unwrap_or_else(|_| image.clone());
        let folder = real.parent().map(Path::to_path_buf).unwrap_or_default();
        let writable = tempfile::NamedTempFile::new_in(&folder).is_ok();
        InstallTarget::AppImage { folder, writable }
    }

    fn self_update(&self) -> bool {
        self.windows || self.appimage.is_some()
    }

    fn list(&self) -> Result<Vec<release::Release>, String> {
        let windows = self.windows;
        let mut cache = self.cache.lock().unwrap_or_else(|e| e.into_inner());
        cache
            .list(
                Instant::now(),
                |etag| fetch_list(&releases_api(), etag),
                |text| parse_list(text, windows),
            )
            .map_err(|error| error.to_string())
    }

    fn install(
        &self,
        release: &release::Release,
        progress: &mut dyn FnMut(u8),
    ) -> Result<(), String> {
        if self.windows {
            install_windows(&release.url, &self.port_dir, progress)
        } else {
            install_appimage(&release.url, self.appimage.as_deref(), progress)
        }
    }

    fn open_page(&self, url: &str) {
        let _ = crate::core::desktop::open_url(url);
    }
}

fn install_appimage(
    url: &str,
    appimage: Option<&Path>,
    report: &mut dyn FnMut(u8),
) -> Result<(), String> {
    let appimage = appimage.ok_or_else(|| "APPIMAGE is not set".to_string())?;
    replace_appimage(url, appimage, report).map_err(|error| error.to_string())?;
    relaunch_appimage(appimage, &crate::core::desktop::host_environment())
        .map_err(|error| error.to_string())
}

/// Python `work()`: the zip is fetched and unpacked, then the new launcher copies itself over
/// this installation once this one has closed. The published `.sha256` is checked when the
/// release has one (the Python launcher never checked it, spec 5.6 does). Unpacking uses the
/// `zip` crate's `extract`, which refuses names that leave the folder.
fn install_windows(url: &str, port_dir: &Path, report: &mut dyn FnMut(u8)) -> Result<(), String> {
    fn text(error: impl std::fmt::Display) -> String {
        error.to_string()
    }
    let dir = update_dir();
    let _ = fs::remove_dir_all(&dir);
    fs::create_dir_all(&dir).map_err(text)?;
    let archive = dir.join("update.zip");
    let expected = release_checksum(url).ok();
    download(url, &archive, expected.as_deref(), report).map_err(text)?;
    let new = dir.join("new");
    let file = fs::File::open(&archive).map_err(text)?;
    zip::ZipArchive::new(file)
        .and_then(|mut package| package.extract(&new))
        .map_err(text)?;
    let _ = fs::remove_file(&archive);
    let folder = find_launcher(&new)
        .ok_or_else(|| format!("{PACKAGED_EXE} is missing from the download"))?;
    let mut command = Command::new(folder.join(PACKAGED_EXE));
    command
        .arg("--install-update")
        .arg(port_dir)
        .arg(std::process::id().to_string())
        .current_dir(&folder)
        .stdin(Stdio::null());
    crate::core::platform::prepare(&mut command);
    command.spawn().map(drop).map_err(text)
}

/// The folder under `root` that holds the launcher (Python `rglob`).
fn find_launcher(root: &Path) -> Option<PathBuf> {
    for entry in fs::read_dir(root).ok()?.flatten() {
        let path = entry.path();
        if path.is_dir() {
            if let Some(found) = find_launcher(&path) {
                return Some(found);
            }
        } else if entry
            .file_name()
            .to_string_lossy()
            .eq_ignore_ascii_case(PACKAGED_EXE)
        {
            return Some(root.to_path_buf());
        }
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;
    use sha2::{Digest, Sha256};
    use std::io::Cursor;

    const NEW_APPIMAGE: &[u8] = b"\x7fELF new appimage";

    fn cache_release(version: &str) -> release::Release {
        release::Release {
            id: release::ReleaseId::parse(&format!("v{version}"), false).unwrap(),
            published: "2026-11-24T00:00:00Z".to_string(),
            url: format!("https://example.test/{version}.zip"),
            page: RELEASES_PAGE.to_string(),
        }
    }

    /// `parse` for the cache tests: the text is the version.
    fn parse_version(text: &str) -> Result<Vec<release::Release>, UpdateError> {
        Ok(vec![cache_release(text)])
    }

    fn listed(text: &str, etag: &str) -> Result<Fetched, UpdateError> {
        Ok(Fetched::List {
            text: text.to_string(),
            etag: Some(etag.to_string()),
        })
    }

    #[test]
    fn a_fresh_list_answers_repeated_checks_without_asking() {
        let mut cache = ReleaseCache::default();
        let start = Instant::now();
        let first = cache.list(start, |_| listed("0.7.6", "\"a\""), parse_version);
        assert_eq!(first.unwrap(), vec![cache_release("0.7.6")]);
        for seconds in [1, 30, 299] {
            let at = start + Duration::from_secs(seconds);
            let again = cache.list(at, |_| panic!("asked GitHub again"), parse_version);
            assert_eq!(again.unwrap(), vec![cache_release("0.7.6")]);
        }
    }

    #[test]
    fn a_stale_list_is_asked_with_its_etag() {
        let mut cache = ReleaseCache::default();
        let start = Instant::now();
        let first = cache.list(
            start,
            |etag| {
                assert_eq!(etag, None);
                listed("0.7.6", "\"a\"")
            },
            parse_version,
        );
        assert!(first.is_ok());
        let later = start + LIST_FRESH + Duration::from_secs(1);
        let same = cache.list(
            later,
            |etag| {
                assert_eq!(etag, Some("\"a\""));
                Ok(Fetched::NotModified)
            },
            parse_version,
        );
        assert_eq!(same.unwrap(), vec![cache_release("0.7.6")]);
        // The 304 refreshed it: the next check right after asks nothing.
        let next = cache.list(
            later + Duration::from_secs(5),
            |_| panic!("asked"),
            parse_version,
        );
        assert!(next.is_ok());
        let much_later = later + LIST_FRESH * 2;
        let changed = cache.list(much_later, |_| listed("0.7.7", "\"b\""), parse_version);
        assert_eq!(changed.unwrap(), vec![cache_release("0.7.7")]);
    }

    #[test]
    fn a_rate_limit_says_how_long_and_asks_nothing_until_then() {
        let mut cache = ReleaseCache::default();
        let start = Instant::now();
        let wait = Duration::from_secs(9 * 60 + 10);
        let error = cache
            .list(start, |_| Ok(Fetched::Limited { wait }), parse_version)
            .unwrap_err()
            .to_string();
        assert_eq!(rate_limited_minutes(&error), Some(10));
        let soon = start + Duration::from_secs(60);
        let error = cache
            .list(soon, |_| panic!("asked while limited"), parse_version)
            .unwrap_err()
            .to_string();
        assert_eq!(rate_limited_minutes(&error), Some(9));
        let after = start + wait + Duration::from_secs(1);
        let list = cache.list(after, |_| listed("0.7.6", "\"a\""), parse_version);
        assert!(list.is_ok());
    }

    #[test]
    fn a_rate_limit_keeps_answering_with_the_last_list() {
        let mut cache = ReleaseCache::default();
        let start = Instant::now();
        let _ = cache.list(start, |_| listed("0.7.6", "\"a\""), parse_version);
        let later = start + LIST_FRESH * 2;
        let wait = Duration::from_secs(600);
        let kept = cache.list(later, |_| Ok(Fetched::Limited { wait }), parse_version);
        assert_eq!(kept.unwrap(), vec![cache_release("0.7.6")]);
        let soon = later + Duration::from_secs(1);
        let kept = cache.list(soon, |_| panic!("asked while limited"), parse_version);
        assert!(kept.is_ok());
    }

    #[test]
    fn a_failed_ask_is_not_kept() {
        let mut cache = ReleaseCache::default();
        let start = Instant::now();
        let failed = cache.list(
            start,
            |_| Err(UpdateError::Http("offline".into())),
            parse_version,
        );
        assert!(failed.is_err());
        let list = cache.list(start, |_| listed("0.7.6", "\"a\""), parse_version);
        assert!(list.is_ok());
    }

    #[test]
    fn the_wait_comes_from_githubs_headers() {
        let headers = |pairs: &'static [(&'static str, &'static str)]| {
            move |name: &str| {
                pairs
                    .iter()
                    .find(|(key, _)| *key == name)
                    .map(|(_, value)| value.to_string())
            }
        };
        let now = 1_000_000;
        assert_eq!(
            limit_wait(headers(&[("retry-after", "120")]), now),
            Some(Duration::from_secs(120))
        );
        assert_eq!(
            limit_wait(
                headers(&[
                    ("x-ratelimit-remaining", "0"),
                    ("x-ratelimit-reset", "1000600")
                ]),
                now
            ),
            Some(Duration::from_secs(600))
        );
        // A reset already past still waits a moment.
        assert_eq!(
            limit_wait(
                headers(&[
                    ("x-ratelimit-remaining", "0"),
                    ("x-ratelimit-reset", "999000")
                ]),
                now
            ),
            Some(Duration::from_secs(1))
        );
        // Requests left: the 403 is not the rate limit.
        assert_eq!(
            limit_wait(headers(&[("x-ratelimit-remaining", "12")]), now),
            None
        );
        assert_eq!(limit_wait(headers(&[]), now), None);
        assert_eq!(rate_limited_minutes("rate-limited:3"), Some(3));
        assert_eq!(rate_limited_minutes("http status 403"), None);
    }

    #[test]
    fn versions_are_their_digit_runs() {
        assert_eq!(version_tuple("windows-v2.6.10"), vec![2, 6, 10]);
        assert!(version_tuple("none").is_empty());
    }

    #[test]
    fn a_garbled_checksum_file_is_not_installed() {
        for text in ["not a hash at all\n", "", "   \n", &"g".repeat(64)] {
            let error = parse_checksum(text).unwrap_err();
            assert_eq!(error.to_string(), "the release has no valid checksum");
        }
        let digest = "AB".repeat(32);
        let text = format!("{digest} *spartanport-x86_64.AppImage\n");
        assert_eq!(parse_checksum(&text).unwrap(), digest.to_lowercase());
    }

    fn sha(bytes: &[u8]) -> String {
        Sha256::digest(bytes)
            .iter()
            .map(|b| format!("{b:02x}"))
            .collect()
    }

    fn target_in(dir: &Path) -> PathBuf {
        let target = dir.join("games").join("spartanport.AppImage");
        std::fs::create_dir_all(target.parent().unwrap()).unwrap();
        std::fs::write(&target, b"old appimage").unwrap();
        target
    }

    fn leftovers(target: &Path) -> Vec<String> {
        let mut names: Vec<String> = std::fs::read_dir(target.parent().unwrap())
            .unwrap()
            .map(|e| e.unwrap().file_name().to_string_lossy().into_owned())
            .collect();
        names.sort();
        names
    }

    #[test]
    fn a_matching_download_replaces_the_target() {
        let dir = tempfile::tempdir().unwrap();
        let target = target_in(dir.path());
        let mut source = Cursor::new(NEW_APPIMAGE.to_vec());
        let expected = sha(NEW_APPIMAGE);
        download_from(
            &mut source,
            Some(NEW_APPIMAGE.len() as u64),
            &target,
            Some(&expected),
            &mut |_| {},
        )
        .unwrap();
        assert_eq!(std::fs::read(&target).unwrap(), NEW_APPIMAGE);
        assert_eq!(leftovers(&target), ["spartanport.AppImage"]);
    }

    #[test]
    fn progress_reaches_one_hundred_percent() {
        let dir = tempfile::tempdir().unwrap();
        let target = target_in(dir.path());
        let mut seen = Vec::new();
        let mut source = Cursor::new(NEW_APPIMAGE.to_vec());
        download_from(
            &mut source,
            Some(NEW_APPIMAGE.len() as u64),
            &target,
            None,
            &mut |p| seen.push(p),
        )
        .unwrap();
        assert_eq!(seen.last(), Some(&100));
    }

    #[test]
    fn progress_is_reported_only_when_it_changes() {
        let dir = tempfile::tempdir().unwrap();
        let target = target_in(dir.path());
        let data = vec![7u8; (3 << 20) + 5];
        let mut seen = Vec::new();
        download_from(
            &mut Cursor::new(data.clone()),
            Some(data.len() as u64),
            &target,
            None,
            &mut |p| seen.push(p),
        )
        .unwrap();
        assert_eq!(seen, vec![33, 66, 99, 100]);
        seen.clear();
        download_from(&mut Cursor::new(data), None, &target, None, &mut |p| {
            seen.push(p)
        })
        .unwrap();
        assert_eq!(seen, vec![0]);
    }

    #[test]
    fn a_download_that_does_not_match_the_checksum_leaves_the_target_alone() {
        let dir = tempfile::tempdir().unwrap();
        let target = target_in(dir.path());
        let mut source = Cursor::new(NEW_APPIMAGE.to_vec());
        let wrong = "0".repeat(64);
        let error = download_from(
            &mut source,
            Some(NEW_APPIMAGE.len() as u64),
            &target,
            Some(&wrong),
            &mut |_| {},
        )
        .unwrap_err();
        assert!(error.to_string().contains("checksum"));
        assert_eq!(std::fs::read(&target).unwrap(), b"old appimage");
        assert_eq!(leftovers(&target), ["spartanport.AppImage"]);
    }

    #[test]
    fn linux_updates_only_as_an_appimage() {
        let with = |k: &str| (k == "APPIMAGE").then(|| "/games/spartanport.AppImage".to_string());
        let without = |_: &str| None;
        let empty = |_: &str| Some(String::new());
        assert!(can_self_update(&with, false));
        assert!(!can_self_update(&without, false));
        assert!(!can_self_update(&empty, false));
    }

    #[test]
    fn windows_always_updates() {
        assert!(can_self_update(&|_| None, true));
    }

    #[test]
    fn the_update_folder_is_under_the_temp_folder() {
        assert_eq!(
            update_dir(),
            std::env::temp_dir().join("sanctuaryport-update")
        );
    }

    fn map(pairs: &[(&str, &str)]) -> IndexMap<String, String> {
        pairs
            .iter()
            .map(|(k, v)| (k.to_string(), v.to_string()))
            .collect()
    }

    #[test]
    fn the_old_mount_does_not_leak_into_the_new_appimage() {
        let env = map(&[
            ("APPIMAGE", "/games/spartanport.AppImage"),
            ("APPDIR", "/tmp/.mount_spartanportabc"),
            ("ARGV0", "x"),
            ("OWD", "/home"),
            (
                "LD_LIBRARY_PATH",
                "/tmp/.mount_spartanportabc/usr/lib:/opt/lib",
            ),
            ("HOME", "/h"),
        ]);
        let out = relaunch_environment(&env);
        for name in ["APPIMAGE", "APPDIR", "ARGV0", "OWD"] {
            assert!(!out.contains_key(name));
        }
        assert_eq!(out["LD_LIBRARY_PATH"], "/opt/lib");
        assert_eq!(out["HOME"], "/h");
    }

    #[test]
    fn a_library_path_that_was_only_the_mount_is_dropped() {
        let env = map(&[
            ("APPDIR", "/tmp/.mount_spartanportabc"),
            ("LD_LIBRARY_PATH", "/tmp/.mount_spartanportabc/usr/lib"),
        ]);
        assert!(!relaunch_environment(&env).contains_key("LD_LIBRARY_PATH"));
    }

    #[test]
    fn a_library_path_is_kept_without_an_appdir() {
        let env = map(&[("LD_LIBRARY_PATH", "/opt/lib")]);
        assert_eq!(relaunch_environment(&env)["LD_LIBRARY_PATH"], "/opt/lib");
    }

    #[test]
    fn the_host_is_this_binary() {
        let host = GitHubReleases::from_env(Path::new("port"));
        assert_eq!(host.installed(), ReleaseId::this());
    }

    #[test]
    fn the_api_lists_one_page_of_releases() {
        assert!(RELEASES_API.ends_with("/releases?per_page=100"));
    }

    fn put(root: &Path, rel: &str, text: &str) {
        let path = root.join(rel);
        fs::create_dir_all(path.parent().unwrap()).unwrap();
        fs::write(path, text).unwrap();
    }

    fn read(root: &Path, rel: &str) -> String {
        fs::read_to_string(root.join(rel)).unwrap()
    }

    #[test]
    fn user_files_include_settings_and_icon() {
        assert_eq!(
            USER_FILES,
            [
                "user",
                "out",
                "mods",
                "sanctuary.ini",
                "settings.json",
                "game_icon.ico",
                "mods.json",
                "mods_presets.json",
                "patches.json",
                "last_run.log",
                "last_run.jsonl",
                "gamecontrollerdb.txt",
                "SanctuaryPort-data",
            ]
        );
    }

    #[test]
    fn updater_preserves_profiles() {
        // The mapper's saved controllers belong to the player.
        let name = crate::core::controller_mappings::FILENAME;
        assert!(USER_FILES.contains(&name));
        let dir = tempfile::tempdir().unwrap();
        let (source, target) = (dir.path().join("src"), dir.path().join("dst"));
        put(&source, "SanctuaryPort.exe", "new");
        put(&source, name, "theirs");
        put(&target, name, "mine");
        install_over(&source, &target, 1, &mut || {}).unwrap();
        assert_eq!(read(&target, "SanctuaryPort.exe"), "new");
        assert_eq!(read(&target, name), "mine");
    }

    #[test]
    fn installing_skips_the_players_files_at_any_depth() {
        let dir = tempfile::tempdir().unwrap();
        let (source, target) = (dir.path().join("src"), dir.path().join("dst"));
        put(&source, "SanctuaryPort.exe", "new");
        put(&source, "bin/a.exe", "a");
        put(&source, "user/x", "x");
        put(&source, "docs/out/y", "y");
        put(&source, "settings.json", "theirs");
        put(&target, "SanctuaryPort.exe", "old");
        put(&target, "settings.json", "mine");
        put(&target, "user/save", "save");
        install_over(&source, &target, 1, &mut || {}).unwrap();
        assert_eq!(read(&target, "SanctuaryPort.exe"), "new");
        assert_eq!(read(&target, "bin/a.exe"), "a");
        assert_eq!(read(&target, "settings.json"), "mine");
        assert_eq!(read(&target, "user/save"), "save");
        assert!(!target.join("user/x").exists());
        assert!(!target.join("docs/out").exists());
    }

    #[test]
    fn names_match_without_case_on_windows() {
        assert!(is_user_file(std::ffi::OsStr::new("Settings.JSON"), true));
        assert!(!is_user_file(std::ffi::OsStr::new("Settings.JSON"), false));
    }

    #[test]
    fn files_only_in_the_target_stay() {
        let dir = tempfile::tempdir().unwrap();
        let (source, target) = (dir.path().join("src"), dir.path().join("dst"));
        put(&source, "SanctuaryPort.exe", "new");
        put(&target, "fsr4_411/a.bin", "keep");
        install_over(&source, &target, 1, &mut || {}).unwrap();
        assert_eq!(read(&target, "fsr4_411/a.bin"), "keep");
    }

    #[test]
    fn a_failed_copy_is_tried_again() {
        let dir = tempfile::tempdir().unwrap();
        let (source, target) = (dir.path().join("src"), dir.path().join("dst"));
        put(&source, "SanctuaryPort.exe", "new");
        fs::create_dir_all(target.join("SanctuaryPort.exe")).unwrap();
        let mut pauses = 0;
        let blocker = target.join("SanctuaryPort.exe");
        install_over(&source, &target, 3, &mut || {
            pauses += 1;
            fs::remove_dir(&blocker).unwrap();
        })
        .unwrap();
        assert_eq!(pauses, 1);
        assert_eq!(read(&target, "SanctuaryPort.exe"), "new");
    }

    #[test]
    fn copying_gives_up_after_the_last_attempt() {
        let dir = tempfile::tempdir().unwrap();
        let (source, target) = (dir.path().join("src"), dir.path().join("dst"));
        put(&source, "SanctuaryPort.exe", "new");
        fs::create_dir_all(target.join("SanctuaryPort.exe")).unwrap();
        let mut pauses = 0;
        let result = install_over(&source, &target, 3, &mut || pauses += 1);
        assert!(result.is_err());
        assert_eq!(pauses, 2);
    }

    #[test]
    fn a_folder_with_spaces_and_accents_installs() {
        let dir = tempfile::tempdir().unwrap();
        let source = dir.path().join("src");
        let target = dir.path().join("Jogos Ação").join("SanctuaryPort");
        put(&source, "bin/a.exe", "a");
        install_over(&source, &target, 1, &mut || {}).unwrap();
        assert_eq!(read(&target, "bin/a.exe"), "a");
    }
}
