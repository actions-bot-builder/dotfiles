//! D-Bus control plane for explicit plasmoid actions.

use std::collections::HashMap;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::mpsc::{sync_channel, Receiver, SyncSender, TrySendError};
use zbus::blocking::connection::Builder;
use zbus::blocking::Connection;
use zbus::interface;
use zbus::zvariant::{OwnedObjectPath, OwnedValue};

pub const BUS_NAME: &str = "org.dotfiles.Watchers";
pub const OBJECT_PATH: &str = "/org/dotfiles/Watchers/Plasmoids";
pub const INTERFACE: &str = "org.dotfiles.Watchers.Plasmoids";
static NEXT_REQUEST: AtomicU64 = AtomicU64::new(0);

#[derive(Debug)]
pub enum Action {
    RefreshDiskUsage(String),
    RefreshSmart(String),
    RefreshDevices(String),
    RequestPssSnapshot(String),
    SubscribePss {
        request_id: String,
        consumer_id: String,
    },
    RenewPss {
        consumer_id: String,
    },
    UnsubscribePss {
        consumer_id: String,
    },
    MountDevice {
        request_id: String,
        device: String,
    },
    UnmountDevice {
        request_id: String,
        device: String,
    },
    Completed {
        request_id: String,
        success: bool,
        error: String,
    },
}

pub type ActionSender = SyncSender<Action>;
pub type ActionReceiver = Receiver<Action>;
pub type CompletionSender = ActionSender;

pub fn send_completion(
    sender: &CompletionSender,
    request_id: String,
    success: bool,
    error: String,
) {
    if sender
        .try_send(Action::Completed {
            request_id,
            success,
            error,
        })
        .is_err()
    {
        eprintln!("watchers plasmoids: completion queue is full or unavailable");
    }
}

pub fn action_channel() -> (ActionSender, ActionReceiver) {
    sync_channel(64)
}

pub fn serve(sender: ActionSender) -> Result<Connection, String> {
    let connection = Builder::session()
        .map_err(|err| format!("could not connect to the session bus: {err}"))?
        .name(BUS_NAME)
        .map_err(|err| format!("could not claim {BUS_NAME}: {err}"))?
        .serve_at(OBJECT_PATH, PlasmoidsInterface { sender })
        .map_err(|err| format!("could not register plasmoid IPC: {err}"))?
        .build()
        .map_err(|err| format!("could not start plasmoid IPC: {err}"))?;
    Ok(connection)
}

struct PlasmoidsInterface {
    sender: ActionSender,
}

#[interface(name = "org.dotfiles.Watchers.Plasmoids")]
impl PlasmoidsInterface {
    #[zbus(name = "RefreshDiskUsage")]
    fn refresh_disk_usage(&self) -> Result<String, zbus::fdo::Error> {
        self.submit(Action::RefreshDiskUsage)
    }

    #[zbus(name = "RefreshSmart")]
    fn refresh_smart(&self) -> Result<String, zbus::fdo::Error> {
        self.submit(Action::RefreshSmart)
    }

    #[zbus(name = "RefreshDevices")]
    fn refresh_devices(&self) -> Result<String, zbus::fdo::Error> {
        self.submit(Action::RefreshDevices)
    }

    #[zbus(name = "RequestPssSnapshot")]
    fn request_pss_snapshot(&self) -> Result<String, zbus::fdo::Error> {
        self.submit(Action::RequestPssSnapshot)
    }

    #[zbus(name = "SubscribePss")]
    fn subscribe_pss(&self, consumer_id: &str) -> Result<String, zbus::fdo::Error> {
        if consumer_id.is_empty() || consumer_id.len() > 128 {
            return Err(zbus::fdo::Error::InvalidArgs(
                "invalid PSS consumer id".into(),
            ));
        }
        self.submit(|request_id| Action::SubscribePss {
            request_id,
            consumer_id: consumer_id.to_string(),
        })
    }

    #[zbus(name = "RenewSubscription")]
    fn renew_subscription(&self, consumer_id: &str) -> Result<bool, zbus::fdo::Error> {
        if consumer_id.is_empty() || consumer_id.len() > 128 {
            return Err(zbus::fdo::Error::InvalidArgs(
                "invalid PSS consumer id".into(),
            ));
        }
        self.sender
            .try_send(Action::RenewPss {
                consumer_id: consumer_id.to_string(),
            })
            .map_err(channel_error)?;
        Ok(true)
    }

    #[zbus(name = "UnsubscribePss")]
    fn unsubscribe_pss(&self, consumer_id: &str) -> Result<bool, zbus::fdo::Error> {
        if consumer_id.is_empty() || consumer_id.len() > 128 {
            return Err(zbus::fdo::Error::InvalidArgs(
                "invalid PSS consumer id".into(),
            ));
        }
        self.sender
            .try_send(Action::UnsubscribePss {
                consumer_id: consumer_id.to_string(),
            })
            .map_err(channel_error)?;
        Ok(true)
    }

    #[zbus(name = "MountDevice")]
    fn mount_device(&self, device: &str) -> Result<String, zbus::fdo::Error> {
        validate_device(device)?;
        self.submit(|request_id| Action::MountDevice {
            request_id,
            device: device.to_string(),
        })
    }

    #[zbus(name = "UnmountDevice")]
    fn unmount_device(&self, device: &str) -> Result<String, zbus::fdo::Error> {
        validate_device(device)?;
        self.submit(|request_id| Action::UnmountDevice {
            request_id,
            device: device.to_string(),
        })
    }

    #[zbus(name = "GetStatus")]
    fn get_status(&self) -> String {
        format!("{{\"status\":\"running\",\"pid\":{}}}", std::process::id())
    }
}

impl PlasmoidsInterface {
    fn submit(
        &self,
        make_action: impl FnOnce(String) -> Action,
    ) -> Result<String, zbus::fdo::Error> {
        let request_id = next_request_id();
        self.sender
            .try_send(make_action(request_id.clone()))
            .map_err(channel_error)?;
        Ok(request_id)
    }
}

fn next_request_id() -> String {
    format!(
        "{}-{}",
        std::process::id(),
        NEXT_REQUEST.fetch_add(1, Ordering::Relaxed)
    )
}

fn channel_error(error: TrySendError<Action>) -> zbus::fdo::Error {
    match error {
        TrySendError::Full(_) => {
            zbus::fdo::Error::LimitsExceeded("watcher action queue is full".into())
        }
        TrySendError::Disconnected(_) => {
            zbus::fdo::Error::Failed("watcher action queue is unavailable".into())
        }
    }
}

fn validate_device(device: &str) -> Result<(), zbus::fdo::Error> {
    if !device.starts_with("/dev/")
        || device.len() <= 5
        || !device[5..]
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'_' | b'.' | b'-'))
    {
        return Err(zbus::fdo::Error::InvalidArgs(
            "invalid device identifier".into(),
        ));
    }
    Ok(())
}

pub fn emit_completion(connection: &Connection, request_id: &str, success: bool, error: &str) {
    if let Err(err) = connection.emit_signal(
        None::<&str>,
        OBJECT_PATH,
        INTERFACE,
        "RequestCompleted",
        &(request_id, success, error),
    ) {
        eprintln!("watchers plasmoids: could not emit request completion: {err}");
    }
}

pub fn mount_or_unmount(device: &str, mount: bool) -> Result<(), String> {
    validate_device(device).map_err(|err| err.to_string())?;
    let connection =
        Connection::system().map_err(|err| format!("could not connect to UDisks2: {err}"))?;
    let name = &device[5..];
    let object_path =
        OwnedObjectPath::try_from(format!("/org/freedesktop/UDisks2/block_devices/{name}"))
            .map_err(|err| format!("invalid UDisks2 object path for {device}: {err}"))?;
    let options = HashMap::<String, OwnedValue>::new();
    if mount {
        let reply = connection
            .call_method(
                Some("org.freedesktop.UDisks2"),
                object_path.as_str(),
                Some("org.freedesktop.UDisks2.Filesystem"),
                "Mount",
                &(options,),
            )
            .map_err(|err| format!("could not mount {device}: {err}"))?;
        let _: String = reply
            .body()
            .deserialize()
            .map_err(|err| format!("could not mount {device}: {err}"))?;
    } else {
        connection
            .call_method(
                Some("org.freedesktop.UDisks2"),
                object_path.as_str(),
                Some("org.freedesktop.UDisks2.Filesystem"),
                "Unmount",
                &(options,),
            )
            .map_err(|err| format!("could not unmount {device}: {err}"))?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::{action_channel, validate_device, Action, PlasmoidsInterface};

    #[test]
    fn rejects_arbitrary_paths_and_shell_metacharacters() {
        assert!(validate_device("/dev/sda1").is_ok());
        assert!(validate_device("/dev/mapper-root").is_ok());
        assert!(validate_device("/dev/sda1;touch /tmp/x").is_err());
        assert!(validate_device("/tmp/disk").is_err());
    }

    #[test]
    fn action_queue_returns_an_id_and_never_grows_unbounded() {
        let (sender, receiver) = action_channel();
        let api = PlasmoidsInterface { sender };
        let id = api.refresh_disk_usage().unwrap();
        assert!(!id.is_empty());
        assert!(matches!(
            receiver.try_recv(),
            Ok(Action::RefreshDiskUsage(_))
        ));
    }
}
