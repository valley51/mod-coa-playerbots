import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--module", type=Path, default=Path(__file__).resolve().parents[1] / "module")
    module = parser.parse_args().module
    compiler = shutil.which("cl")
    if not compiler:
        raise SystemExit("MSVC developer environment is required")
    with tempfile.TemporaryDirectory(prefix="coa-training-") as directory:
        executable = Path(directory) / "training_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"), str(module / "tests/training_data_tests.cpp"),
                        str(module / "src/training/TrainingScenario.cpp"), "/Fe:" + str(executable)],
                       cwd=directory, check=True)
        subprocess.run([str(executable)], check=True)

        persona = Path(directory) / "humanlike_persona_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_persona_tests.cpp"), "/Fe:" + str(persona)],
                       cwd=directory, check=True)
        subprocess.run([str(persona)], check=True)

        behavior = Path(directory) / "humanlike_behavior_policy_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_behavior_policy_tests.cpp"), "/Fe:" + str(behavior)],
                       cwd=directory, check=True)
        subprocess.run([str(behavior)], check=True)

        scheduler = Path(directory) / "humanlike_scheduler_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_scheduler_tests.cpp"), "/Fe:" + str(scheduler)],
                       cwd=directory, check=True)
        subprocess.run([str(scheduler)], check=True)

        adaptive = Path(directory) / "humanlike_adaptive_budget_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_adaptive_budget_tests.cpp"), "/Fe:" + str(adaptive)],
                       cwd=directory, check=True)
        subprocess.run([str(adaptive)], check=True)

        memory_queue = Path(directory) / "humanlike_memory_queue_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_memory_queue_tests.cpp"), "/Fe:" + str(memory_queue)],
                       cwd=directory, check=True)
        subprocess.run([str(memory_queue)], check=True)

        relationships = Path(directory) / "humanlike_relationship_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_relationship_tests.cpp"), "/Fe:" + str(relationships)],
                       cwd=directory, check=True)
        subprocess.run([str(relationships)], check=True)

        memory_ledger = Path(directory) / "humanlike_memory_ledger_stub_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "tests/memory_ledger_stub"),
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_memory_ledger_stub_tests.cpp"),
                        "/Fe:" + str(memory_ledger)], cwd=directory, check=True)
        subprocess.run([str(memory_ledger)], check=True)

        model_contract = Path(directory) / "humanlike_model_contract_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_model_contract_tests.cpp"), "/Fe:" + str(model_contract)],
                       cwd=directory, check=True)
        subprocess.run([str(model_contract)], check=True)

        model_worker = Path(directory) / "humanlike_model_worker_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_model_worker_tests.cpp"), "/Fe:" + str(model_worker)],
                       cwd=directory, check=True)
        subprocess.run([str(model_worker)], check=True)

        model_runtime = Path(directory) / "humanlike_model_runtime_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_model_runtime_tests.cpp"), "/Fe:" + str(model_runtime)],
                       cwd=directory, check=True)
        subprocess.run([str(model_runtime)], check=True)

        advisory_inbox = Path(directory) / "humanlike_model_advisory_inbox_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_model_advisory_inbox_tests.cpp"),
                        "/Fe:" + str(advisory_inbox)], cwd=directory, check=True)
        subprocess.run([str(advisory_inbox)], check=True)

        social_request = Path(directory) / "humanlike_social_dialogue_request_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_social_dialogue_request_tests.cpp"),
                        "/Fe:" + str(social_request)], cwd=directory, check=True)
        subprocess.run([str(social_request)], check=True)

        social_consumer = Path(directory) / "humanlike_social_dialogue_consumer_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_social_dialogue_consumer_tests.cpp"),
                        "/Fe:" + str(social_consumer)], cwd=directory, check=True)
        subprocess.run([str(social_consumer)], check=True)

        social_chat_policy = Path(directory) / "humanlike_social_chat_policy_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_social_chat_policy_tests.cpp"),
                        "/Fe:" + str(social_chat_policy)], cwd=directory, check=True)
        subprocess.run([str(social_chat_policy)], check=True)

        social_chat_queue = Path(directory) / "humanlike_social_chat_pending_queue_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_social_chat_pending_queue_tests.cpp"),
                        "/Fe:" + str(social_chat_queue)], cwd=directory, check=True)
        subprocess.run([str(social_chat_queue)], check=True)

        tick_latency = Path(directory) / "humanlike_tick_latency_window_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_tick_latency_window_tests.cpp"),
                        "/Fe:" + str(tick_latency)], cwd=directory, check=True)
        subprocess.run([str(tick_latency)], check=True)

        local_model = Path(directory) / "humanlike_local_model_provider_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_local_model_provider_tests.cpp"),
                        "/Fe:" + str(local_model)], cwd=directory, check=True)
        subprocess.run([str(local_model)], check=True)

        local_transport = Path(directory) / "humanlike_local_model_http_transport_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_local_model_http_transport_tests.cpp"),
                        "/Fe:" + str(local_transport)], cwd=directory, check=True)
        subprocess.run([str(local_transport)], check=True)

        local_http_integration = Path(directory) / "humanlike_local_model_http_integration_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "src"),
                        str(module / "tests/humanlike_local_model_http_integration_tests.cpp"),
                        "/Fe:" + str(local_http_integration)], cwd=directory, check=True)
        subprocess.run([sys.executable, "-B",
                        str(module / "tests/test_local_model_http_integration.py"),
                        "--exe", str(local_http_integration)], check=True)

        resolver = Path(directory) / "spell_resolver_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "tests/resolver_stub"),
                        "/I" + str(module / "tests/stub"), "/I" + str(module / "src"),
                        str(module / "tests/spell_resolver_tests.cpp"),
                        str(module / "src/engine/SpellResolver.cpp"), "/Fe:" + str(resolver)],
                       cwd=directory, check=True)
        subprocess.run([str(resolver)], check=True)
        decisions = Path(directory) / "combat_decisions_tests.exe"
        subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/utf-8", "/O2",
                        "/I" + str(module / "tests/stub"), "/I" + str(module / "src"),
                        str(module / "tests/combat_decisions_tests.cpp"), "/Fe:" + str(decisions)],
                       cwd=directory, check=True)
        subprocess.run([str(decisions)], check=True)
    subprocess.run([sys.executable, "-B", str(module / "tests/test_training_reports.py")], check=True)
    subprocess.run([sys.executable, "-B", str(module / "tests/test_ci_compare.py")], check=True)
    subprocess.run([sys.executable, "-B", str(module / "tests/test_coa_build_tools.py")], check=True)
    subprocess.run([sys.executable, "-B", str(module / "tests/test_ollama_smoke.py")], check=True)
    subprocess.run([sys.executable, "-B", str(module / "tests/test_bot_world_social_chat_integration.py")], check=True)
    subprocess.run([sys.executable, "-B", str(module / "tests/test_worldserver_resource_capture.py")], check=True)
    subprocess.run([sys.executable, "-B", str(module / "tests/test_analyze_worldserver_load.py")], check=True)


if __name__ == "__main__":
    main()
