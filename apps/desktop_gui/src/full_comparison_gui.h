// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <functional>

class QMenu;
class QAction;
class QWidget;
class GuiPresenter;
struct NumericExampleGraph;

void add_full_comparison_action(QMenu*,QAction*,GuiPresenter&,QWidget*,
    std::function<void(NumericExampleGraph)> load);
