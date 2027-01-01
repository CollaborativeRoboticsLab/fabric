from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
import types
import sys


PACKAGE_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PACKAGE_ROOT))

SCRIPT_PATHS = [
    PACKAGE_ROOT / 'scripts' / 'export_experience.py',
    PACKAGE_ROOT / 'scripts' / 'export_core_graph_debug.py',
    PACKAGE_ROOT / 'scripts' / 'export_prompt_decision_support.py',
    PACKAGE_ROOT / 'scripts' / 'export_reasoning_outcomes.py',
    PACKAGE_ROOT / 'scripts' / 'export_retrieval_prompt_audit.py',
    PACKAGE_ROOT / 'scripts' / 'export_terminal_success_analysis.py',
    PACKAGE_ROOT / 'scripts' / 'get_plan_score_explanation.py',
    PACKAGE_ROOT / 'scripts' / 'get_scoring_epoch.py',
    PACKAGE_ROOT / 'scripts' / 'ingest_plan_feedback.py',
    PACKAGE_ROOT / 'scripts' / 'record_plan_feedback.py',
    PACKAGE_ROOT / 'scripts' / 'record_scoring_epoch.py',
    PACKAGE_ROOT / 'scripts' / 'replay_plan_score.py',
    PACKAGE_ROOT / 'scripts' / 'summarize_planner_prompt_audit.py',
    PACKAGE_ROOT / 'scripts' / 'verify_plan_score_explanation.py',
]


def install_ros_stubs(monkeypatch) -> None:
    if 'rclpy' not in sys.modules:
        rclpy_module = types.ModuleType('rclpy')
        rclpy_module.init = lambda *args, **kwargs: None
        rclpy_module.shutdown = lambda *args, **kwargs: None
        rclpy_module.spin_until_future_complete = lambda *args, **kwargs: None
        monkeypatch.setitem(sys.modules, 'rclpy', rclpy_module)

    if 'rclpy.node' not in sys.modules:
        node_module = types.ModuleType('rclpy.node')

        class Node:
            def __init__(self, *args, **kwargs):
                pass

        node_module.Node = Node
        monkeypatch.setitem(sys.modules, 'rclpy.node', node_module)

    if 'fabric_msgs' not in sys.modules:
        monkeypatch.setitem(sys.modules, 'fabric_msgs', types.ModuleType('fabric_msgs'))

    if 'fabric_msgs.srv' not in sys.modules:
        srv_module = types.ModuleType('fabric_msgs.srv')

        def make_service_type(name: str):
            request_type = type('Request', (), {})
            return type(name, (), {'Request': request_type})

        for service_name in [
            'GetPlanScoreExplanation',
            'GetScoringEpoch',
            'RecordPlanFeedback',
            'RecordScoringEpoch',
            'ScorePlan',
        ]:
            setattr(srv_module, service_name, make_service_type(service_name))

        monkeypatch.setitem(sys.modules, 'fabric_msgs.srv', srv_module)


def load_module(script_path: Path):
    spec = spec_from_file_location(script_path.stem, script_path)
    assert spec is not None
    assert spec.loader is not None
    module = module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_python_entrypoints_import_and_expose_main(monkeypatch):
    install_ros_stubs(monkeypatch)
    for script_path in SCRIPT_PATHS:
        module = load_module(script_path)
        assert callable(getattr(module, 'main', None)), (
            f'{script_path.name} does not expose main()'
        )


def test_standard_launch_proxy_defaults_and_opt_out():
    from launch import LaunchContext
    from launch.actions import DeclareLaunchArgument, IncludeLaunchDescription
    from launch.substitutions import LaunchConfiguration
    from launch.utilities import perform_substitutions

    module = load_module(PACKAGE_ROOT / 'launch' / 'fabric.launch.py')
    description = module.generate_launch_description()
    declaration = next(
        action for action in description.entities
        if isinstance(action, DeclareLaunchArgument)
        and action.name == 'start_launch_proxy'
    )
    capabilities = next(
        action for action in description.entities
        if isinstance(action, IncludeLaunchDescription)
    )
    context = LaunchContext()
    assert perform_substitutions(context, declaration.default_value) == 'true'
    declaration.execute(context)
    assert capabilities.condition is None
    forwarded = dict(capabilities.launch_arguments)['enable_launch_proxy']
    child = capabilities.launch_description_source.get_launch_description(context)
    proxy = next(action for action in child.entities if action.condition is not None)
    context.launch_configurations['enable_launch_proxy'] = forwarded.perform(context)
    assert proxy.condition.evaluate(context)
    context.launch_configurations['start_launch_proxy'] = 'false'
    context.launch_configurations['enable_launch_proxy'] = forwarded.perform(context)
    assert not proxy.condition.evaluate(context)
    assert LaunchConfiguration('start_launch_proxy').perform(context) == 'false'


def test_fabric_launch_passes_optional_gui_defaults_without_starting_nodes(monkeypatch):
    from launch import LaunchContext
    from launch.actions import DeclareLaunchArgument

    module = load_module(PACKAGE_ROOT / 'launch' / 'fabric.launch.py')
    calls = []
    monkeypatch.setattr(module, 'Node', lambda **kwargs: calls.append(kwargs))
    description = module.generate_launch_description()
    declaration = next(
        action for action in description.entities
        if isinstance(action, DeclareLaunchArgument) and action.name == 'gui_profile_defaults_path'
    )
    context = LaunchContext()
    declaration.execute(context)
    fabric = next(call for call in calls if call['name'] == 'fabric_server')
    defaults = fabric['parameters'][-1]['experience.gui_profile_defaults_path']
    assert defaults.evaluate(context) == ''
    context.launch_configurations['gui_profile_defaults_path'] = '/tmp/defaults with spaces.yaml'
    calls.clear()
    module.generate_launch_description()
    fabric = next(call for call in calls if call['name'] == 'fabric_server')
    defaults = fabric['parameters'][-1]['experience.gui_profile_defaults_path']
    assert defaults.evaluate(context) == '/tmp/defaults with spaces.yaml'
