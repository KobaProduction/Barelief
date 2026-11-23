#include <core_app/editor_example_graph.h>
#include <core_app/numeric_default_graph.h>
#include <pipeline/graph_value_access.h>

application::editor_graph::NumericProcessingGraph editor_example_graph(const NumericExampleGraph& example) {
    return pipeline::editor_graph(example.graph);
}
