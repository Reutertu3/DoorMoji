//! The show of the reel: it sends texts, emotes, a sequence and effects to the DoorMoji simulator at fixed times,
//! with the encoders of DoorMoji Studio.
//!
//!   reel-feed 127.0.0.1:7777            # the show, times from the connection
//!   reel-feed --emotes DIR              # all emotes as 16 x 16 PNG files, for the motion graphics
//!
//! The times of the show are in `show()` (ms). The simulator prints the video time of each message (`rec MS TYPE`).

use std::sync::Arc;
use std::time::{Duration, Instant};

use doormojistudio::link::{Conn, Shared};
use doormojistudio::proto::{self, Text};
use doormojistudio::sequence::{Sequence, Step, Transition};
use doormojistudio::emotes;

const BG: [u8; 3] = [16, 17, 14];

fn text(t: &str, fg: [u8; 3], size: u16, scroll: bool) -> Vec<u8> {
    proto::text(&Text { text: t, fg, bg: BG, size, scroll })
}

fn emote(name: &str) -> Vec<u8> {
    let e = emotes::EMOTES.iter().find(|e| e.name == name).unwrap_or_else(|| panic!("no emote {name}"));
    let mut im = e.image();
    im.background = BG;
    proto::image(&im).expect("emote fits")
}

fn step(frame: Vec<u8>, transition: Transition) -> Step {
    let (kind, payload) = proto::unframe(&frame).expect("own frame");
    Step { kind, payload: payload.to_vec(), hold_ms: 1600, transition, transition_ms: 700 }
}

enum Act {
    One(Vec<u8>),
    Frames(Vec<Vec<u8>>),
}

fn show() -> Vec<(u64, &'static str, Act)> {
    use Act::*;
    let warm = [245, 238, 222];
    let mut v = vec![
        (7000, "text", One(text("Come in!", [168, 214, 130], 170, false))),
        (9200, "text", One(text("Back in\n5 min", [255, 184, 77], 130, false))),
        (11400, "text", One(text("Bitte nicht\nstören", [255, 120, 104], 110, false))),
        (13600, "scroll", One(text("Parcels go to no. 12, thank you!  ", warm, 220, true))),
    ];
    let names = ["Smile", "Heart", "Coffee", "Ghost", "Mushroom", "Rocket", "Cat", "Pizza", "Disco ball", "Thumbs up"];
    for (i, n) in names.iter().enumerate() {
        v.push((18000 + 650 * i as u64, "emote", One(emote(n))));
    }
    let seq = Sequence {
        name: "Front door".into(),
        random: false,
        steps: vec![
            step(text("Good\nmorning", warm, 140, false), Transition::Cut),
            step(emote("Sun"), Transition::Fade),
            step(text("Coffee\nfirst", [242, 156, 114], 150, false), Transition::Slide),
            step(emote("Coffee"), Transition::FlipClock),
            step(text("Open\n9 – 17", [168, 214, 130], 150, false), Transition::FlipDisc),
            step(emote("Cat"), Transition::Dissolve),
            step(text("See you!", [255, 214, 10], 170, false), Transition::Blinds),
        ],
    };
    v.push((24800, "sequence", Frames(seq.frames())));
    let fx = |list: &[(u8, u8)], content: Vec<u8>| One(proto::effect(list, &content).expect("effect"));
    v.push((40600, "christmas", fx(&[(1, 5), (4, 6)], text("Merry\nChristmas", warm, 130, false))));
    v.push((44100, "fireworks", fx(&[(2, 7), (3, 5)], text("Happy\n2027!", [255, 214, 10], 150, false))));
    v.push((47600, "sparkle", fx(&[(3, 8)], emote("Gem"))));
    v.push((50600, "lights", fx(&[(4, 7)], text("Welcome\nhome", warm, 140, false))));
    v
}

fn wait(shared: &Shared, f: impl Fn(&doormojistudio::link::State) -> bool) {
    let start = Instant::now();
    while !f(&shared.state()) {
        assert!(start.elapsed() < Duration::from_secs(20), "timeout");
        std::thread::sleep(Duration::from_millis(2));
    }
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.first().map(String::as_str) == Some("--emotes") {
        let dir = std::path::Path::new(args.get(1).expect("--emotes DIR"));
        std::fs::create_dir_all(dir).unwrap();
        for (i, e) in emotes::EMOTES.iter().enumerate() {
            let im = e.image();
            let px = &im.frames[0].1;
            let png = image::RgbaImage::from_fn(im.width.into(), im.height.into(), |x, y| {
                let c = usize::from(px[(y * u32::from(im.width) + x) as usize]);
                // Index 0 is the background of an emote: transparent here.
                let [r, g, b] = im.palette[c];
                image::Rgba([r, g, b, if c == 0 { 0 } else { 255 }])
            });
            png.save(dir.join(format!("{i:03}.png"))).unwrap();
        }
        println!("{} emotes", emotes::EMOTES.len());
        return;
    }
    let addr = args.first().cloned().unwrap_or_else(|| "127.0.0.1:7777".into());
    let shared = Arc::new(Shared::default());
    shared.tcp_connect(addr);
    wait(&shared, |s| s.conn == Conn::Ready);
    let start = Instant::now();
    for (at, name, act) in show() {
        let due = Duration::from_millis(at);
        if let Some(d) = due.checked_sub(start.elapsed()) {
            std::thread::sleep(d);
        }
        match act {
            Act::One(f) => {
                assert!(shared.begin_send(&f));
                shared.tcp_send(f);
            }
            Act::Frames(frames) => {
                shared.tcp_send(shared.begin_frames(frames).expect("idle link"));
                while shared.state().sending.is_some() {
                    if let Some(next) = shared.take_outbox() {
                        shared.tcp_send(next);
                    }
                    std::thread::sleep(Duration::from_millis(1));
                }
            }
        }
        wait(&shared, |s| s.sending.is_none());
        let ok = shared.state().message.clone().is_some_and(|m| m.0);
        println!("{:6} ms {name}: {}", start.elapsed().as_millis(), if ok { "ok" } else { "FAILED" });
        assert!(ok, "{name}");
    }
}
