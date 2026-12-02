// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <functional>

class QMenu;
class QAction;
class MainWindow;
class GuiPresenter;
struct NumericExampleGraph;

using FullComparisonLoader=std::function<void(NumericExampleGraph,std::function<void()>)>;
void add_full_comparison_action(QMenu*,QAction*,GuiPresenter&,MainWindow*,
    FullComparisonLoader load);
