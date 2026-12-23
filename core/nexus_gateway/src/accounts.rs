//! Player accounts, kept in SQLite.
//!
//! An account is a player id and a display name. How a player proves they
//! own one is kept apart from the account itself: today the only way is a
//! password (`password_logins`), hashed with Argon2id. A Steam sign-in will
//! be another table linking a Steam id to an account, beside this one,
//! without changing accounts or tickets (ADR-014).
//!
//! Names are unique ignoring case ("Rook" and "rook" are the same name), and
//! shown as typed.

use argon2::password_hash::{PasswordHash, PasswordHasher, PasswordVerifier, SaltString};
use argon2::Argon2;
use nexus_net::PlayerId;
use rand_core::OsRng;
use rusqlite::{params, Connection, OptionalExtension};
use std::path::Path;
use std::time::{SystemTime, UNIX_EPOCH};

pub const NAME_MIN: usize = 3;
pub const NAME_MAX: usize = 16;
pub const PASSWORD_MIN: usize = 8;
pub const PASSWORD_MAX: usize = 128;

/// A player's account.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Account {
    /// The id tickets carry: who the player is to every realm server.
    pub player: PlayerId,
    pub name: String,
}

#[derive(Debug, PartialEq, Eq)]
pub enum AccountError {
    /// The name breaks the naming rules (the text says which).
    BadName(String),
    /// The password breaks the rules (the text says which).
    BadPassword(String),
    NameTaken,
    /// Unknown name or wrong password: deliberately not told apart.
    WrongLogin,
    Storage(String),
}

impl std::fmt::Display for AccountError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            AccountError::BadName(why) | AccountError::BadPassword(why) => f.write_str(why),
            AccountError::NameTaken => f.write_str("that name is taken"),
            AccountError::WrongLogin => f.write_str("wrong name or password"),
            AccountError::Storage(e) => write!(f, "account storage: {e}"),
        }
    }
}

impl From<rusqlite::Error> for AccountError {
    fn from(e: rusqlite::Error) -> Self {
        AccountError::Storage(e.to_string())
    }
}

/// Checks a name against the rules; returns the key it's unique by.
pub fn check_name(name: &str) -> Result<String, AccountError> {
    let len = name.chars().count();
    if !(NAME_MIN..=NAME_MAX).contains(&len) {
        return Err(AccountError::BadName(format!(
            "names are {NAME_MIN} to {NAME_MAX} characters"
        )));
    }
    if !name
        .chars()
        .all(|c| c.is_ascii_alphanumeric() || c == '_' || c == '-')
    {
        return Err(AccountError::BadName(
            "names use letters, digits, '_' and '-' only".into(),
        ));
    }
    if !name.starts_with(|c: char| c.is_ascii_alphabetic()) {
        return Err(AccountError::BadName("names start with a letter".into()));
    }
    Ok(name.to_ascii_lowercase())
}

pub fn check_password(password: &str) -> Result<(), AccountError> {
    let len = password.chars().count();
    if len < PASSWORD_MIN {
        return Err(AccountError::BadPassword(format!(
            "passwords are at least {PASSWORD_MIN} characters"
        )));
    }
    if len > PASSWORD_MAX {
        return Err(AccountError::BadPassword(format!(
            "passwords are at most {PASSWORD_MAX} characters"
        )));
    }
    Ok(())
}

/// The account database.
pub struct AccountStore {
    db: Connection,
    /// Checked against when the name is unknown, so a wrong name takes as
    /// long to refuse as a wrong password (no telling which names exist
    /// from timing).
    decoy: String,
}

const SCHEMA: &str = "
CREATE TABLE IF NOT EXISTS accounts (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    name       TEXT    NOT NULL,
    name_key   TEXT    NOT NULL UNIQUE,
    created_at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS password_logins (
    account_id INTEGER PRIMARY KEY REFERENCES accounts(id),
    hash       TEXT    NOT NULL
);
";

impl AccountStore {
    /// Opens (creating if needed) the database at `path`.
    pub fn open(path: &Path) -> Result<Self, AccountError> {
        if let Some(dir) = path.parent().filter(|d| !d.as_os_str().is_empty()) {
            std::fs::create_dir_all(dir).map_err(|e| AccountError::Storage(e.to_string()))?;
        }
        Self::with(Connection::open(path)?)
    }

    /// A database that lives only as long as this value (tests).
    pub fn in_memory() -> Result<Self, AccountError> {
        Self::with(Connection::open_in_memory()?)
    }

    fn with(db: Connection) -> Result<Self, AccountError> {
        db.execute_batch(SCHEMA)?;
        db.pragma_update(None, "foreign_keys", true)?;
        Ok(Self {
            db,
            decoy: hash("decoy password, never matches")?,
        })
    }

    pub fn count(&self) -> Result<u64, AccountError> {
        Ok(self
            .db
            .query_row("SELECT COUNT(*) FROM accounts", [], |r| r.get(0))?)
    }

    /// Makes an account that signs in with `password`.
    pub fn create(&mut self, name: &str, password: &str) -> Result<Account, AccountError> {
        let key = check_name(name)?;
        check_password(password)?;
        let hash = hash(password)?;
        let tx = self.db.transaction()?;
        let taken: Option<i64> = tx
            .query_row(
                "SELECT id FROM accounts WHERE name_key = ?1",
                params![key],
                |r| r.get(0),
            )
            .optional()?;
        if taken.is_some() {
            return Err(AccountError::NameTaken);
        }
        tx.execute(
            "INSERT INTO accounts (name, name_key, created_at) VALUES (?1, ?2, ?3)",
            params![name, key, unix_now()],
        )?;
        let id = tx.last_insert_rowid();
        tx.execute(
            "INSERT INTO password_logins (account_id, hash) VALUES (?1, ?2)",
            params![id, hash],
        )?;
        tx.commit()?;
        Ok(Account {
            player: id as PlayerId,
            name: name.to_owned(),
        })
    }

    /// The account `name` names, if `password` is its password.
    pub fn verify(&self, name: &str, password: &str) -> Result<Account, AccountError> {
        let found: Option<(i64, String, String)> = match check_name(name) {
            Ok(key) => self
                .db
                .query_row(
                    "SELECT a.id, a.name, p.hash FROM accounts a
                     JOIN password_logins p ON p.account_id = a.id
                     WHERE a.name_key = ?1",
                    params![key],
                    |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?)),
                )
                .optional()?,
            Err(_) => None,
        };
        let stored = found.as_ref().map_or(self.decoy.as_str(), |f| f.2.as_str());
        let matches = matches(stored, password)?;
        match found {
            Some((id, name, _)) if matches => Ok(Account {
                player: id as PlayerId,
                name,
            }),
            _ => Err(AccountError::WrongLogin),
        }
    }
}

fn hash(password: &str) -> Result<String, AccountError> {
    let salt = SaltString::generate(&mut OsRng);
    Argon2::default()
        .hash_password(password.as_bytes(), &salt)
        .map(|h| h.to_string())
        .map_err(|e| AccountError::Storage(format!("hashing: {e}")))
}

fn matches(stored: &str, password: &str) -> Result<bool, AccountError> {
    let parsed = PasswordHash::new(stored)
        .map_err(|e| AccountError::Storage(format!("stored hash: {e}")))?;
    Ok(Argon2::default()
        .verify_password(password.as_bytes(), &parsed)
        .is_ok())
}

fn unix_now() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0, |d| d.as_secs() as i64)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn accounts_sign_in_with_their_password_only() {
        let mut store = AccountStore::in_memory().unwrap();
        let rook = store.create("Rook", "correct horse").unwrap();
        let wren = store.create("wren_2", "battery staple").unwrap();
        assert_ne!(rook.player, wren.player);
        assert_eq!(store.count().unwrap(), 2);

        // Any case finds the account; the name comes back as it was made.
        assert_eq!(store.verify("rOOK", "correct horse").unwrap(), rook);
        assert_eq!(
            store.verify("Rook", "Correct horse"),
            Err(AccountError::WrongLogin)
        );
        assert_eq!(
            store.verify("Nobody", "correct horse"),
            Err(AccountError::WrongLogin)
        );
        assert_eq!(
            store.verify("!!", "whatever1"),
            Err(AccountError::WrongLogin)
        );
    }

    #[test]
    fn names_are_unique_ignoring_case() {
        let mut store = AccountStore::in_memory().unwrap();
        store.create("Rook", "correct horse").unwrap();
        assert_eq!(
            store.create("ROOK", "another password"),
            Err(AccountError::NameTaken)
        );
    }

    #[test]
    fn names_and_passwords_follow_the_rules() {
        let mut store = AccountStore::in_memory().unwrap();
        for bad in [
            "ab",
            "a_name_far_too_long",
            "has space",
            "9lives",
            "émile",
            "",
        ] {
            assert!(
                matches!(
                    store.create(bad, "long enough"),
                    Err(AccountError::BadName(_))
                ),
                "{bad:?} accepted"
            );
        }
        assert!(matches!(
            store.create("Rook", "short"),
            Err(AccountError::BadPassword(_))
        ));
        assert!(matches!(
            store.create("Rook", &"x".repeat(PASSWORD_MAX + 1)),
            Err(AccountError::BadPassword(_))
        ));
        assert_eq!(store.count().unwrap(), 0);
    }

    #[test]
    fn accounts_outlive_the_gateway() {
        let dir = std::env::temp_dir().join(format!("nexus_gateway_test_{}", std::process::id()));
        let path = dir.join("accounts.db");
        let _ = std::fs::remove_file(&path);
        let rook = AccountStore::open(&path)
            .unwrap()
            .create("Rook", "correct horse")
            .unwrap();
        let again = AccountStore::open(&path).unwrap();
        assert_eq!(again.verify("rook", "correct horse").unwrap(), rook);
        drop(again);
        let _ = std::fs::remove_dir_all(&dir);
    }
}
