// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <pipeline/numeric_engine.h>
#if defined(BARELIEF_MIR_PREPARED_OPERATIONS)
#include <core_app/scheme_editor/numeric_node_operations.h>
std::vector<numeric_editor::ResearchNodeDescriptor> research_gui_catalogue(const pipeline::NumericEngine*);
#endif

std::unique_ptr<pipeline::NumericEngine> make_research_gui_engine(pipeline::AudioSourceFactory,unsigned);
