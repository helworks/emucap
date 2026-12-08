use super::*;

fn args(movie: Option<&str>, frames: Option<u64>, buttons: &[&str]) -> TimelineAdvanceArgs {
    TimelineAdvanceArgs {
        movie: movie.map(String::from),
        frames,
        buttons: buttons.iter().map(|b| b.to_string()).collect(),
    }
}

#[test]
fn advance_takes_exactly_one_of_movie_or_frames() {
    assert!(rows(args(None, None, &[])).is_err());
    assert!(rows(args(Some("0:a\n"), Some(1), &[])).is_err());
    assert!(rows(args(Some("0:a\n"), None, &["b"])).is_err());
    assert!(rows(args(None, Some(0), &[])).is_err());
    assert!(rows(args(None, Some(timeline::MAX_ADVANCE_FRAMES + 1), &[])).is_err());
}

#[test]
fn a_frames_advance_holds_the_same_buttons_on_every_frame() {
    let rows = rows(args(None, Some(3), &["A", " right "])).unwrap();
    assert_eq!(rows.len(), 3);
    assert!(rows
        .iter()
        .all(|row| row.buttons == vec!["a".to_string(), "right".to_string()]));
}

#[test]
fn a_movie_advance_uses_the_shared_grammar() {
    let rows = rows(args(Some("0:a\n1:\n2:b\n"), None, &[])).unwrap();
    assert_eq!(rows.len(), 3);
    assert!(rows[1].buttons.is_empty());
}
