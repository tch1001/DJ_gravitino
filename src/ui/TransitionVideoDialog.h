// A cancellable, isolated portrait-export window; never leases live audio.
#pragma once
#include "transitions/Transition.h"
class QWidget;
namespace gvt {
void showTransitionVideoExport(const GvtFile& file, QWidget* parent);
}
