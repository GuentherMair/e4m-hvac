#pragma once

namespace e4m::ui_button {

// Posts UiEvent::BtnSetup at the 3 s hold and BtnReset at the 10 s hold of
// the front button (GPIO41). One small task owns the Button and sleeps until
// the next edge or deadline. Idempotent; false if pin, ISR or task fail.
bool start();

}  // namespace e4m::ui_button
