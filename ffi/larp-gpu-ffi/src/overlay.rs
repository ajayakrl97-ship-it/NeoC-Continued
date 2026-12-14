//! The layer's panel in the middle of the output, for the C++ settings menu
//! (src/hle/settings_menu.cpp, the Rust's larp-hle settings/menu.rs):
//! `overlay::show` and `overlay::hide`. Declared in
//! `include/larp/ffi/gpu_rust_runtime.h`.

use larp_gpu::overlay::{self, Band, Panel, Row, Span, Tone};

/// A span of a row: `len` bytes of UTF-8 at `text`, at `column` of the
/// panel's grid. `tone`: 0 heading, 1 text, 2 dim, 3 value, 4 fixed, 5 now,
/// 6 later (anything else is drawn as text).
#[repr(C)]
pub struct OverlaySpan {
    pub text: *const u8,
    pub len: usize,
    pub column: u16,
    pub tone: u8,
}

/// A row: `count` spans at `spans`. `band`: 0 plain, 1 the title row, 2 the
/// selected row, 3 a rule (anything else is a plain row).
#[repr(C)]
pub struct OverlayRow {
    pub spans: *const OverlaySpan,
    pub count: usize,
    pub band: u8,
}

fn tone_of(tone: u8) -> Tone {
    match tone {
        0 => Tone::Heading,
        2 => Tone::Dim,
        3 => Tone::Value,
        4 => Tone::Fixed,
        5 => Tone::Now,
        6 => Tone::Later,
        _ => Tone::Text,
    }
}

fn band_of(band: u8) -> Band {
    match band {
        1 => Band::Title,
        2 => Band::Selected,
        3 => Band::Rule,
        _ => Band::Plain,
    }
}

/// `overlay::show`: the panel of `count` rows at `rows`, `columns` wide,
/// shown in the middle from the next present on. The texts are copied.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn larp_rs_overlay_show(columns: u16, rows: *const OverlayRow, count: usize) {
    // SAFETY: the caller gave `count` rows at `rows`, each with its spans
    // and each span with its text, all readable for the call.
    let rows = if rows.is_null() { &[][..] } else { unsafe { std::slice::from_raw_parts(rows, count) } };
    let rows = rows
        .iter()
        .map(|row| {
            // SAFETY: as above.
            let spans =
                if row.spans.is_null() { &[][..] } else { unsafe { std::slice::from_raw_parts(row.spans, row.count) } };
            Row {
                band: band_of(row.band),
                spans: spans
                    .iter()
                    .map(|span| {
                        let text = if span.text.is_null() {
                            String::new()
                        } else {
                            // SAFETY: as above.
                            String::from_utf8_lossy(unsafe { std::slice::from_raw_parts(span.text, span.len) })
                                .into_owned()
                        };
                        Span { column: span.column, text, tone: tone_of(span.tone) }
                    })
                    .collect(),
            }
        })
        .collect();
    overlay::show(Panel { columns, rows });
}

/// `overlay::hide`: no panel in the middle from the next present on.
#[unsafe(no_mangle)]
pub extern "C" fn larp_rs_overlay_hide() {
    overlay::hide();
}

// The Neo menu (patches/rust/rr/0345): `overlay::show_menu`.

#[repr(C)]
pub struct MenuText {
    pub text: *const u8,
    pub len: usize,
}

#[repr(C)]
pub struct MenuRowC {
    pub label: MenuText,
    pub value: MenuText,
    pub when: MenuText,
    pub choices: *const MenuText,
    pub choice_count: usize,
    pub chosen: i32,
    pub selected: u8,
    pub editing: u8,
    pub locked: u8,
    pub when_tone: u8,
}

#[repr(C)]
pub struct MenuC {
    pub tabs: *const MenuText,
    pub tab_count: usize,
    pub tab: usize,
    pub rows: *const MenuRowC,
    pub row_count: usize,
    pub first: usize,
    pub total: usize,
    pub at: usize,
    pub page_about: MenuText,
    pub label: MenuText,
    pub about: MenuText,
    pub effect: MenuText,
    pub effect_tone: u8,
    pub def: MenuText,
    pub key: MenuText,
    pub status: MenuText,
    pub hints: MenuText,
}

fn menu_text(t: &MenuText) -> String {
    if t.text.is_null() || t.len == 0 {
        return String::new();
    }
    // SAFETY: the caller's UTF-8 bytes, alive for the call.
    String::from_utf8_lossy(unsafe { std::slice::from_raw_parts(t.text, t.len) }).into_owned()
}

fn menu_slice<'a, T>(ptr: *const T, len: usize) -> &'a [T] {
    // SAFETY: the caller's array of `len`, alive for the call.
    if ptr.is_null() || len == 0 { &[] } else { unsafe { std::slice::from_raw_parts(ptr, len) } }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn larp_rs_menu_show(menu: *const MenuC) {
    if menu.is_null() {
        return;
    }
    // SAFETY: the caller's view, alive for the call; everything is copied.
    let m = unsafe { &*menu };
    let rows = menu_slice(m.rows, m.row_count)
        .iter()
        .map(|r| overlay::MenuRow {
            label: menu_text(&r.label),
            value: menu_text(&r.value),
            when: menu_text(&r.when),
            choices: menu_slice(r.choices, r.choice_count).iter().map(menu_text).collect(),
            chosen: usize::try_from(r.chosen).ok(),
            selected: r.selected != 0,
            editing: r.editing != 0,
            locked: r.locked != 0,
            when_tone: r.when_tone,
        })
        .collect();
    overlay::show_menu(overlay::MenuView {
        tabs: menu_slice(m.tabs, m.tab_count).iter().map(menu_text).collect(),
        tab: m.tab,
        rows,
        first: m.first,
        total: m.total,
        at: m.at,
        page_about: menu_text(&m.page_about),
        label: menu_text(&m.label),
        about: menu_text(&m.about),
        effect: menu_text(&m.effect),
        effect_tone: m.effect_tone,
        def: menu_text(&m.def),
        key: menu_text(&m.key),
        status: menu_text(&m.status),
        hints: menu_text(&m.hints),
    });
}
