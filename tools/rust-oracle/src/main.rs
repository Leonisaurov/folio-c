use folio_store::crypto::{
    load_keyring, save_keyring, Cipher, KdfParams,
};
use std::path::Path;

/* Rust oracle used only to cross-check the C implementation against the
 * original. Two directions:
 *
 *   create DIR              creates a keyring + encrypted file, prints phrase
 *   check DIR "phrase..."   recovers the key from the phrase, decrypts nota.enc
 */
fn main() {
    let args: Vec<String> = std::env::args().collect();
    let mode = args.get(1).map(String::as_str).unwrap_or("create");
    if mode == "note-roundtrip" {
        /* Parses a note with the original Rust model and rewrites it: proves
         * C-only fields (e.g. top-level "groups") survive a Rust rewrite. */
        let input = args.get(2).expect("falta el JSON de entrada");
        let output = args.get(3).expect("falta el JSON de salida");
        let bytes = std::fs::read(input).unwrap();
        let note = folio_core::model::Note::from_json(&bytes).unwrap();
        std::fs::write(output, note.to_pretty_json().unwrap()).unwrap();
        println!("ROUNDTRIP OK");
        return;
    }
    let dir = args.get(2).expect("falta el directorio");
    let root = Path::new(dir);
    std::fs::create_dir_all(root.join(".folio")).unwrap();
    match mode {
        "create" => {
            let (cipher, keyring, phrase) =
                Cipher::create("correcta", &KdfParams::fast()).unwrap();
            save_keyring(root, &keyring).unwrap();
            let encrypted = cipher.encrypt(b"nota secreta desde Rust").unwrap();
            std::fs::write(root.join("nota.enc"), &encrypted).unwrap();
            println!("{phrase}");
        }
        "check" => {
            let phrase = args.get(3).expect("falta la frase");
            let keyring = load_keyring(root).unwrap();
            let cipher = Cipher::from_recovery(phrase, &keyring).unwrap();
            let encrypted = std::fs::read(root.join("nota.enc")).unwrap();
            let plain = cipher.decrypt(&encrypted).unwrap();
            println!("OK {}", String::from_utf8_lossy(&plain));
        }
        "open" => {
            let phrase = args.get(3).expect("falta la frase");
            let store = folio_store::repository::Store::open_with_recovery(root, phrase)
                .expect("no se pudo abrir la bóveda C");
            for book in store.list_books().unwrap() {
                for summary in store.notes(&book).unwrap() {
                    let note = store.load_note(&book, &summary.id).unwrap();
                    println!(
                        "BOOK {} NOTE {} TITLE {}",
                        book.meta.title,
                        summary.id,
                        note.display_title()
                    );
                }
            }
        }
        other => panic!("modo desconocido: {other}"),
    }
}
