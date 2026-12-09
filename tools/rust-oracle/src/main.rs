use folio_store::crypto::{save_keyring, Cipher, KdfParams};
use std::path::Path;

fn main() {
    let dir = std::env::args().nth(1).expect("falta el directorio");
    let root = Path::new(&dir);
    std::fs::create_dir_all(root.join(".folio")).unwrap();
    let (cipher, keyring, phrase) = Cipher::create("correcta", &KdfParams::fast()).unwrap();
    save_keyring(root, &keyring).unwrap();
    let encrypted = cipher.encrypt(b"nota secreta desde Rust").unwrap();
    std::fs::write(root.join("nota.enc"), &encrypted).unwrap();
    println!("{phrase}");
}
