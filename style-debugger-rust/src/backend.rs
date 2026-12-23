use qtbridge::qobject;

/// The status line the gallery writes to. It stands in for the C++ tab's
/// `statusMessage` signal: the QML side calls a slot instead of emitting.
#[derive(Default)]
pub struct Backend {
    status_text: String,
    status_is_error: bool,
}

#[qobject(Singleton)]
impl Backend {
    qproperty!("statusText", Member = status_text, Notify = status_changed);
    qproperty!(
        "statusIsError",
        Member = status_is_error,
        Notify = status_changed
    );

    #[qsignal(qml_name = "statusChanged")]
    fn status_changed(&mut self);

    #[qslot]
    fn announce(&mut self, message: String) {
        self.status_text = message;
        self.status_is_error = false;
        self.status_changed();
    }

    #[qslot(qml_name = "reportError")]
    fn report_error(&mut self, message: String) {
        self.status_text = message;
        self.status_is_error = true;
        self.status_changed();
    }
}
