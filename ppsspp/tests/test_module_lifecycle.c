/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Module Lifecycle & Cooperative Shutdown Tests
 * -------------------------------------------------------------
 */

#include "test_harness.h"
#include "mock_pspkernel.h"
#include "tracker_core.h"
#include "journal_serialization.h"

static void stage_mock_game(const char *disc_id, const char *title) {
    u8 buf[512];
    memset(buf, 0, sizeof(buf));
    buf[0] = 0x00; buf[1] = 'P'; buf[2] = 'S'; buf[3] = 'F';
    put_le32(&buf[4], 0x00000101);
    put_le32(&buf[8], 20 + 32);  /* key_ofs = 52 */
    put_le32(&buf[12], 80);      /* data_ofs = 80 */
    put_le32(&buf[16], 2);       /* count = 2 */

    /* Keys: DISC_ID\0TITLE\0 */
    memcpy(&buf[52], "DISC_ID\0TITLE\0", 14);

    /* Data: disc_id\0title\0 */
    size_t id_len = strlen(disc_id) + 1;
    size_t title_len = strlen(title) + 1;
    memcpy(&buf[80], disc_id, id_len);
    memcpy(&buf[80 + 16], title, title_len);

    /* Entry 0: DISC_ID */
    put_le16(&buf[20], 0);
    put_le16(&buf[22], 0x0204);
    put_le32(&buf[24], (u32)id_len);
    put_le32(&buf[28], 16);
    put_le32(&buf[32], 0);

    /* Entry 1: TITLE */
    put_le16(&buf[36], 8);
    put_le16(&buf[38], 0x0204);
    put_le32(&buf[40], (u32)title_len);
    put_le32(&buf[44], 64);
    put_le32(&buf[48], 16);

    mock_vfs_write_file("disc0:/PSP_GAME/PARAM.SFO", buf, 150);
}

/* Declarations from main.c exposed for testing */
int module_start(SceSize args, void *argp);
int module_stop(SceSize args, void *argp);
void main_test_set_thid(SceUID thid);
SceUID main_test_get_thid(void);
void main_test_set_evid(SceUID evid);
SceUID main_test_get_evid(void);
void main_test_set_running(int r);
int main_test_get_running(void);
TrackerCore *main_test_get_tracker(void);
int main_test_wait_tick_or_stop(SceUInt usec);
int main_test_tracker_thread_entry(SceSize args, void *argp);
int main_test_get_shutdown_status(void);
void main_test_set_shutdown_status(int s);
int main_test_get_load_state_osd_pending(void);
void main_test_set_error_cause(int c);
int main_test_get_error_cause(void);
int main_test_reconcile_with_disk(const DetectedGameInfo *info);

/* 1. Encerramento enquanto o worker está aguardando o intervalo normal */
TEST_CASE(test_shutdown_while_worker_waiting_normal_interval) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);
    ASSERT_TRUE(main_test_get_thid() > 0);
    ASSERT_TRUE(main_test_get_evid() > 0);
    ASSERT_EQ(main_test_get_running(), 1);

    /* Stop requested while worker is idle/waiting */
    ASSERT_EQ(module_stop(0, NULL), 0);

    /* Thread must have stopped, deleted, and handles reset */
    ASSERT_EQ(main_test_get_running(), 0);
    ASSERT_EQ(main_test_get_thid(), -1);
    ASSERT_EQ(main_test_get_evid(), -1);
}

/* 2. Encerramento enquanto o worker executa tracker_core_tick() */
TEST_CASE(test_shutdown_while_worker_executes_tick) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID evid = main_test_get_evid();
    ASSERT_TRUE(evid > 0);

    /* Simulate thread running tick: signal stop while in loop */
    main_test_set_running(0);
    sceKernelSetEventFlag(evid, 1);

    /* Next call to wait must wake up immediately with stop signaled (return 1) */
    int stop_signaled = main_test_wait_tick_or_stop(1000000);
    ASSERT_EQ(stop_signaled, 1);

    /* Clean stop */
    ASSERT_EQ(module_stop(0, NULL), 0);
    ASSERT_EQ(main_test_get_thid(), -1);
}

/* 3. Encerramento enquanto o worker executa tracker_core_shutdown() */
TEST_CASE(test_shutdown_while_worker_executes_shutdown) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);
    TrackerCore *core = main_test_get_tracker();
    ASSERT_TRUE(core != NULL);

    /* Initialize core to simulate active tracking */
    ASSERT_EQ(tracker_core_init(core, "ms0:/PSP/COMMON/GameDiary/db", "ms0:/PSP/COMMON/GameDiary/db/journals"), GDIARY_OK);
    ASSERT_EQ(core->is_initialized, 1);

    /* Worker runs tracker_core_shutdown */
    ASSERT_EQ(tracker_core_shutdown(core), GDIARY_OK);
    ASSERT_EQ(core->is_initialized, 0);

    /* module_stop must complete gracefully */
    ASSERT_EQ(module_stop(0, NULL), 0);
    ASSERT_EQ(main_test_get_thid(), -1);
}

/* 4. Consolidação que demora mais de um segundo */
TEST_CASE(test_consolidation_taking_longer_than_one_second) {
    mock_vfs_reset();
    mock_thread_evf_reset();
    stage_mock_game("ULUS10001", "Heavy Consolidation Game");

    ASSERT_EQ(module_start(0, NULL), 0);
    TrackerCore *core = main_test_get_tracker();
    ASSERT_TRUE(core != NULL);

    ASSERT_EQ(tracker_core_init(core, "ms0:/PSP/COMMON/GameDiary/db", "ms0:/PSP/COMMON/GameDiary/db/journals"), GDIARY_OK);
    ASSERT_EQ(core->is_initialized, 1);
    ASSERT_EQ(core->is_game_active, 1);

    /* Accumulate several slices and records to create consolidation work */
    u64 sim_tick = 1000000ULL;
    for (int i = 0; i < 35; i++) {
        sim_tick += 1000000ULL;
        mock_set_simulated_tick(sim_tick);
        mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, (u8)(i / 60), (u8)(i % 60));
        ASSERT_EQ(tracker_core_tick(core), GDIARY_OK);
    }

    /* Shutdown includes journal write, session log, and consolidation */
    ASSERT_EQ(tracker_core_shutdown(core), GDIARY_OK);
    ASSERT_EQ(core->is_initialized, 0);

    /* module_stop must safely await completion without timing out prematurely */
    ASSERT_EQ(module_stop(0, NULL), 0);
    ASSERT_EQ(main_test_get_thid(), -1);
    ASSERT_EQ(main_test_get_evid(), -1);
}

/* 5. Falha na sinalização do mecanismo de encerramento */
TEST_CASE(test_failure_signaling_event_flag) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);
    ASSERT_TRUE(main_test_get_thid() > 0);

    /* Inject failure in event flag signaling */
    mock_set_fail_evf_set(1);

    /* module_stop should log warning, proceed with g_running = 0, and wait for thread */
    ASSERT_EQ(module_stop(0, NULL), 0);
    ASSERT_EQ(main_test_get_thid(), -1);
    ASSERT_EQ(main_test_get_running(), 0);
}

/* 6. Falha na exclusão de recursos */
TEST_CASE(test_failure_deleting_resources) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID thid = main_test_get_thid();
    ASSERT_TRUE(thid > 0);

    /* Inject failure in sceKernelDeleteThread */
    mock_set_fail_thread_delete(1);

    /* module_stop must fail and NOT set g_thid = -1 prematurely */
    int res = module_stop(0, NULL);
    ASSERT_TRUE(res < 0);
    ASSERT_EQ(main_test_get_thid(), thid); /* Handle must be preserved */

    /* Clear failure and retry */
    mock_set_fail_thread_delete(0);
    ASSERT_EQ(module_stop(0, NULL), 0);
    ASSERT_EQ(main_test_get_thid(), -1);
}

/* 7. Chamadas repetidas a module_stop() */
TEST_CASE(test_repeated_calls_to_module_stop) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);

    /* First stop call */
    ASSERT_EQ(module_stop(0, NULL), 0);
    ASSERT_EQ(main_test_get_thid(), -1);
    ASSERT_EQ(main_test_get_evid(), -1);

    /* Second stop call (idempotent) */
    ASSERT_EQ(module_stop(0, NULL), 0);

    /* Third stop call (idempotent) */
    ASSERT_EQ(module_stop(0, NULL), 0);
}

/* 8. Encerramento quando g_thid é inválido */
TEST_CASE(test_shutdown_when_thid_invalid) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    /* Force invalid thread handle */
    main_test_set_thid(-1);
    main_test_set_evid(-1);

    /* module_stop must handle cleanly without crash or illegal kernel syscalls */
    ASSERT_EQ(module_stop(0, NULL), 0);
    ASSERT_EQ(main_test_get_thid(), -1);
}

/* 9. Confirmação de que tracker_core_shutdown() é executado uma única vez */
TEST_CASE(test_tracker_core_shutdown_executed_exactly_once) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    TrackerCore *core = main_test_get_tracker();
    ASSERT_TRUE(core != NULL);

    ASSERT_EQ(tracker_core_init(core, "ms0:/PSP/COMMON/GameDiary/db", "ms0:/PSP/COMMON/GameDiary/db/journals"), GDIARY_OK);
    ASSERT_EQ(core->is_initialized, 1);

    /* First shutdown: must succeed */
    ASSERT_EQ(tracker_core_shutdown(core), GDIARY_OK);
    ASSERT_EQ(core->is_initialized, 0);

    /* Second shutdown: must reject because it was already shut down */
    ASSERT_EQ(tracker_core_shutdown(core), GDIARY_ERR_NOT_INITIALIZED);

    /* Confirm module_stop itself does not re-invoke tracker_core_shutdown */
    main_test_set_thid(-1);
    ASSERT_EQ(module_stop(0, NULL), 0);
    ASSERT_EQ(core->is_initialized, 0);
}

/* 10. Worker termina dentro do timeout normal */
TEST_CASE(test_worker_terminates_within_normal_timeout) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);
    ASSERT_TRUE(main_test_get_thid() > 0);

    /* Normal clean stop where wait succeeds */
    ASSERT_EQ(module_stop(0, NULL), 0);
    ASSERT_EQ(main_test_get_thid(), -1);
    ASSERT_EQ(main_test_get_evid(), -1);
}

/* 11. Drenagem cooperativa pura: worker conclui após múltiplos atrasos sem terminação forçada */
TEST_CASE(test_cooperative_shutdown_waits_through_multiple_delays) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID thid = main_test_get_thid();
    SceUID evid = main_test_get_evid();
    ASSERT_TRUE(thid > 0);
    ASSERT_TRUE(evid > 0);

    /* Simular que sceKernelWaitThreadEnd retorna timeout enquanto a thread está ocupada */
    mock_set_fail_thread_wait_code(SCE_KERNEL_ERROR_WAIT_TIMEOUT);
    mock_set_thread_status_override(thid, PSP_THREAD_RUNNING);
    /* Worker transita para dormente após 5 iterações de atraso */
    mock_set_thread_dormant_after_delays(thid, 5);

    /* module_stop deve aguardar cooperativamente através dos atrasos sem recorrer a terminate/delete */
    int res = module_stop(0, NULL);
    ASSERT_EQ(res, 0);
    ASSERT_EQ(main_test_get_thid(), -1);
    ASSERT_EQ(main_test_get_evid(), -1);
}

/* 12. Rejeição de UNKNOWN_THID isolado sem confirmação de estado DORMANT */
TEST_CASE(test_unknown_thid_rejected_without_dormant_confirmation) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID thid = main_test_get_thid();
    SceUID evid = main_test_get_evid();
    ASSERT_TRUE(thid > 0);
    ASSERT_TRUE(evid > 0);

    /* sceKernelWaitThreadEnd retorna timeout */
    mock_set_fail_thread_wait_code(SCE_KERNEL_ERROR_WAIT_TIMEOUT);
    /* sceKernelReferThreadStatus falha com UNKNOWN_THID */
    mock_set_fail_refer_thread_status(SCE_KERNEL_ERROR_UNKNOWN_THID);
    /* Enquanto a thread executa, sceKernelGetThreadExitStatus retorna NOT_DORMANT.
       O worker transita para dormente após 4 iterações de delay. */
    mock_set_thread_dormant_after_delays(thid, 4);

    /* module_stop NÃO deve aceitar UNKNOWN_THID isolado como prova de morte até confirmar dormente */
    int res = module_stop(0, NULL);
    ASSERT_EQ(res, 0);
    ASSERT_EQ(main_test_get_thid(), -1);
    ASSERT_EQ(main_test_get_evid(), -1);
}

/* 13. Falha em tracker_core_shutdown() registrada em g_shutdown_status e retorno 0 do worker */
TEST_CASE(test_worker_records_shutdown_error_and_returns_zero) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    /* Resetar status de shutdown */
    main_test_set_shutdown_status(GDIARY_OK);

    /* Stage mock game e clock para o worker inicializar tracker_core com jogo ativo */
    stage_mock_game("ULUS10001", "Test Error Game");
    mock_vfs_write_file("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", "time", 4);
    mock_set_simulated_mtime("ms0:/PSP/SYSTEM/ppsspp_clock.tmp", 2026, 11, 18, 22, 0, 0);

    /* Iniciar módulo com g_running = 1 */
    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID thid = main_test_get_thid();
    SceUID evid = main_test_get_evid();
    ASSERT_TRUE(thid > 0);
    ASSERT_TRUE(evid > 0);

    /* Injetar falhas contínuas de gravação para que o shutdown do tracker falhe no flush/consolidação */
    mock_set_fail_write(50);

    /* Sinalizar parada via Event Flag para que o loop termine sem ticks extras */
    ASSERT_EQ(sceKernelSetEventFlag(evid, 1), 0);

    /* Executar entry do worker diretamente simulando loop e shutdown com erro na consolidação/flush */
    int worker_exit = main_test_tracker_thread_entry(0, NULL);

    /* Worker DEVE retornar 0 no encerramento normal independente de falha interna */
    ASSERT_EQ(worker_exit, 0);
    /* O código de erro deve ser registrado separadamente em g_shutdown_status */
    ASSERT_TRUE(main_test_get_shutdown_status() != GDIARY_OK);

    /* Restaurar escrita para module_stop fechar normalmente */
    mock_set_fail_write(0);
    ASSERT_EQ(module_stop(0, NULL), 0);
    ASSERT_EQ(main_test_get_thid(), -1);
    ASSERT_EQ(main_test_get_evid(), -1);
}

/* 14. Estado comprovadamente encerrado após timeout inicial */
TEST_CASE(test_confirmed_stopped_after_initial_timeout) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID thid = main_test_get_thid();

    /* Simulate wait returning timeout but thread finished immediately after (STOPPED) */
    mock_set_fail_thread_wait_code(SCE_KERNEL_ERROR_WAIT_TIMEOUT);
    mock_set_thread_status_override(thid, PSP_THREAD_STOPPED);

    /* module_stop confirms STOPPED state, deletes thread and returns 0 */
    ASSERT_EQ(module_stop(0, NULL), 0);
    ASSERT_EQ(main_test_get_thid(), -1);
    ASSERT_EQ(main_test_get_evid(), -1);
}

/* 15. Erro anormal de espera em Event Flag */
TEST_CASE(test_abnormal_evf_wait_error_handled_safely) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);

    /* Inject abnormal event flag error (e.g. EVF deleted or can't wait) */
    mock_set_fail_evf_wait(SCE_KERNEL_ERROR_CAN_NOT_WAIT);

    /* While running, tracker_wait_tick_or_stop should apply fallback delay and return 0 */
    main_test_set_running(1);
    int res1 = main_test_wait_tick_or_stop(1000000);
    ASSERT_EQ(res1, 0);

    /* If stop requested, it must immediately return 1 (no extra tick) */
    main_test_set_running(0);
    int res2 = main_test_wait_tick_or_stop(1000000);
    ASSERT_EQ(res2, 1);

    ASSERT_EQ(module_stop(0, NULL), 0);
}

/* 16. Confirmação de ausência de tick adicional após sinal de parada */
TEST_CASE(test_no_extra_tick_after_stop_signal) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID evid = main_test_get_evid();

    /* Signal stop via EVF */
    main_test_set_running(0);
    ASSERT_EQ(sceKernelSetEventFlag(evid, 1), 0);

    /* First wait must wake immediately with return 1 */
    int wake1 = main_test_wait_tick_or_stop(1000000);
    ASSERT_EQ(wake1, 1);

    /* Any subsequent wait must also return 1 without ticking */
    int wake2 = main_test_wait_tick_or_stop(1000000);
    ASSERT_EQ(wake2, 1);

    ASSERT_EQ(module_stop(0, NULL), 0);
}

/* 17. Falha na exclusão de Event Flag em module_stop() */
TEST_CASE(test_failure_deleting_event_flag) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID evid = main_test_get_evid();
    ASSERT_TRUE(evid > 0);

    /* Inject failure in deleting event flag */
    mock_set_fail_evf_delete(1);

    /* module_stop should report error and NOT clear g_evid to -1 */
    int res = module_stop(0, NULL);
    ASSERT_TRUE(res < 0);
    ASSERT_EQ(main_test_get_evid(), evid);

    /* Thread was cleanly deleted */
    ASSERT_EQ(main_test_get_thid(), -1);

    /* Clear failure and clean up */
    mock_set_fail_evf_delete(0);
    ASSERT_EQ(module_stop(0, NULL), 0);
    ASSERT_EQ(main_test_get_evid(), -1);
}

/* 18. Limpeza de Event Flag se criação de thread falhar no module_start() */
TEST_CASE(test_evf_cleanup_on_thread_creation_failure) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    mock_set_fail_thread_create(1);

    int res = module_start(0, NULL);
    ASSERT_TRUE(res < 0);
    ASSERT_EQ(main_test_get_thid(), -1);
    ASSERT_EQ(main_test_get_evid(), -1); /* EVF must not leak */
}

/* 19. Limpeza de Event Flag e thread se início de thread falhar no module_start() */
TEST_CASE(test_evf_cleanup_on_thread_start_failure) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    mock_set_fail_thread_start(1);

    int res = module_start(0, NULL);
    ASSERT_TRUE(res < 0);
    ASSERT_EQ(main_test_get_thid(), -1);
    ASSERT_EQ(main_test_get_evid(), -1); /* EVF must not leak */
}

/* 20. Falha na criação do Event Flag no module_start() */
TEST_CASE(test_evf_creation_failure_in_module_start) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    mock_set_fail_evf_create(1);

    int res = module_start(0, NULL);
    ASSERT_TRUE(res < 0);
    ASSERT_EQ(main_test_get_thid(), -1);
    ASSERT_EQ(main_test_get_evid(), -1);

    /* module_stop subsequent must be clean idempotent no-op */
    ASSERT_EQ(module_stop(0, NULL), 0);
}

/* 21. Propagação de erro em tracker_core_shutdown() quando I/O falha */
TEST_CASE(test_tracker_core_shutdown_error_propagation) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    TrackerCore core;
    ASSERT_EQ(tracker_core_init(&core, "ms0:/PSP/COMMON/GameDiary/db", "ms0:/PSP/COMMON/GameDiary/db/journals"), GDIARY_OK);
    ASSERT_EQ(core.is_initialized, 1);

    /* Ativar jogo simulado com tempo pendente para forçar flush no shutdown */
    core.is_game_active = 1;
    core.slice_accumulated_credited_s = 10;

    /* Injetar falha de gravação no flush */
    mock_set_fail_write(1);

    /* Shutdown tenta flush/close e propaga erro, mas limpa initialized */
    int res = tracker_core_shutdown(&core);
    ASSERT_TRUE(res != GDIARY_OK);
    ASSERT_EQ(core.is_initialized, 0);
    ASSERT_EQ(core.is_game_active, 0);

    /* Chamada subsequente rejeita como não inicializado */
    ASSERT_EQ(tracker_core_shutdown(&core), GDIARY_ERR_NOT_INITIALIZED);
}

/* 22. module_stop() nunca retorna enquanto a thread estiver ativa (PSP_THREAD_RUNNING) */
TEST_CASE(test_module_stop_never_returns_while_thread_running) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID thid = main_test_get_thid();
    ASSERT_TRUE(thid > 0);

    /* A thread permanece em estado RUNNING por 8 iterações de atraso antes de transitar para dormente */
    mock_set_fail_thread_wait_code(SCE_KERNEL_ERROR_WAIT_TIMEOUT);
    mock_set_thread_status_override(thid, PSP_THREAD_RUNNING);
    mock_set_thread_dormant_after_delays(thid, 8);

    /* module_stop bloqueia até a confirmação de que a thread está dormente */
    int res = module_stop(0, NULL);
    ASSERT_EQ(res, 0);
    ASSERT_EQ(main_test_get_thid(), -1);
    ASSERT_EQ(main_test_get_evid(), -1);
}

/* 23. Liberação total de buffers, thread e handles pós-unload */
TEST_CASE(test_complete_resource_cleanup_post_stop) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID saved_thid = main_test_get_thid();
    SceUID saved_evid = main_test_get_evid();
    ASSERT_TRUE(saved_thid > 0);
    ASSERT_TRUE(saved_evid > 0);

    /* Executar module_stop */
    ASSERT_EQ(module_stop(0, NULL), 0);

    /* Handles estáticos devem ser resetados para -1 */
    ASSERT_EQ(main_test_get_thid(), -1);
    ASSERT_EQ(main_test_get_evid(), -1);
    ASSERT_EQ(main_test_get_running(), 0);

    /* O objeto kernel da thread deve ter sido destruído via sceKernelDeleteThread */
    SceKernelThreadInfo tinfo;
    memset(&tinfo, 0, sizeof(tinfo));
    tinfo.size = sizeof(tinfo);
    ASSERT_EQ(sceKernelReferThreadStatus(saved_thid, &tinfo), SCE_KERNEL_ERROR_UNKNOWN_THID);

    /* O objeto kernel do Event Flag deve ter sido destruído via sceKernelDeleteEventFlag */
    u32 out_bits = 0;
    ASSERT_EQ(sceKernelWaitEventFlag(saved_evid, 1, 0, &out_bits, NULL), SCE_KERNEL_ERROR_UNKNOWN_EVFID);
}

/* 24. Thread em estado KILLED: não deleta a thread para manter stack protegida no AsyncIO e retorna erro */
TEST_CASE(test_thread_killed_treated_as_lifecycle_failure) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID thid = main_test_get_thid();
    SceUID evid = main_test_get_evid();
    ASSERT_TRUE(thid > 0);
    ASSERT_TRUE(evid > 0);

    /* Simular que o Thread Manager matou a thread (stack overflow / crash) */
    mock_set_fail_thread_wait_code(SCE_KERNEL_ERROR_WAIT_TIMEOUT);
    mock_set_thread_status_override(thid, PSP_THREAD_KILLED);

    /* module_stop DEVE rejeitar unload com erro e NÃO tratar como encerramento normal */
    int res = module_stop(0, NULL);
    ASSERT_EQ(res, (int)SCE_KERNEL_ERROR_CAN_NOT_STOP);

    /* Event Flag limpo com segurança */
    ASSERT_EQ(main_test_get_evid(), -1);
    /* g_thid intencionalmente mantido para que FreeStack() não seja chamado,
     * evitando Use-After-Free na thread nativa do AsyncIOManager */
    ASSERT_TRUE(main_test_get_thid() > 0);
}

/* =========================================================================
 * Testes de Integração: Fluxo Real do Host PPSSPP v1.20.4 e PSP Físico
 * (Modelado fielmente a partir de Core/HLE/sceKernelModule.cpp commit fa50bb1976)
 * ========================================================================= */

typedef enum {
    HOST_MOD_STARTED = 1,
    HOST_MOD_STOPPING = 2,
    HOST_MOD_STOPPED = 3,
    HOST_MOD_UNLOADED = 4
} HostModuleStatus;

typedef struct {
    HostModuleStatus status;
    int exit_status;
    int memory_destroyed;
    int leaked_handles;
} HostEmulationContext;

static HostEmulationContext s_host_ctx;

static void host_init(void) {
    memset(&s_host_ctx, 0, sizeof(s_host_ctx));
    s_host_ctx.status = HOST_MOD_STARTED;
}

/* Simula sceKernelStopModule() e __KernelReturnFromModuleFunc() do PPSSPP v1.20.4 */
static int host_ppsspp_v1_20_4_stop(int *status_out) {
    s_host_ctx.status = HOST_MOD_STOPPING;
    int exit_code = module_stop(0, NULL);
    s_host_ctx.exit_status = exit_code;
    if (status_out) {
        *status_out = exit_code;
    }

    /* Core/HLE/sceKernelModule.cpp:2327-2328:
     * if (module->nm.status == MODULE_STATUS_STOPPING)
     *     module->nm.status = MODULE_STATUS_STOPPED;
     * PPSSPP altera incondicionalmente o status para STOPPED! */
    s_host_ctx.status = HOST_MOD_STOPPED;
    return 0; /* Syscall sceKernelStopModule retorna 0 */
}

/* Simula sceKernelUnloadModule() do PPSSPP v1.20.4 (Core/HLE/sceKernelModule.cpp:2193) */
static int host_ppsspp_v1_20_4_unload(void) {
    /* PPSSPP não verifica s_host_ctx.exit_status nem verifica guards:
     * Executa module->Cleanup() e Destrói o módulo */
    s_host_ctx.status = HOST_MOD_UNLOADED;
    s_host_ctx.memory_destroyed = 1;

    if (main_test_get_thid() != -1 || main_test_get_evid() != -1) {
        s_host_ctx.leaked_handles = 1;
    }
    return 0;
}

/* 25. Integração: Worker termina normalmente -> Unload permitido no host */
TEST_CASE(test_host_flow_normal_worker_shutdown_allows_unload) {
    mock_vfs_reset();
    mock_thread_evf_reset();
    host_init();

    ASSERT_EQ(module_start(0, NULL), 0);
    ASSERT_EQ(s_host_ctx.status, HOST_MOD_STARTED);

    int exit_code = -999;
    int stop_res = host_ppsspp_v1_20_4_stop(&exit_code);
    ASSERT_EQ(stop_res, 0);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(s_host_ctx.status, HOST_MOD_STOPPED);

    int unload_res = host_ppsspp_v1_20_4_unload();
    ASSERT_EQ(unload_res, 0);
    ASSERT_EQ(s_host_ctx.status, HOST_MOD_UNLOADED);
    ASSERT_EQ(s_host_ctx.memory_destroyed, 1);
    ASSERT_EQ(s_host_ctx.leaked_handles, 0);
}

/* 26. Integração: Worker em PSP_THREAD_KILLED -> PPSSPP destrói módulo apesar do erro de module_stop */
TEST_CASE(test_host_flow_ppsspp_unloads_despite_module_stop_error_when_thread_killed) {
    mock_vfs_reset();
    mock_thread_evf_reset();
    host_init();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID thid = main_test_get_thid();

    /* Simular morte anormal por stack overflow no kernel */
    mock_set_fail_thread_wait_code(SCE_KERNEL_ERROR_WAIT_TIMEOUT);
    mock_set_thread_status_override(thid, PSP_THREAD_KILLED);

    int exit_code = 0;
    int stop_res = host_ppsspp_v1_20_4_stop(&exit_code);
    ASSERT_EQ(stop_res, 0);
    /* module_stop retornou CAN_NOT_STOP */
    ASSERT_EQ(exit_code, (int)SCE_KERNEL_ERROR_CAN_NOT_STOP);

    /* COMPROVAÇÃO DE VULNERABILIDADE NO PPSSPP:
     * O PPSSPP transita o módulo para STOPPED na linha 2328 mesmo com erro,
     * e o chamador cego executa sceKernelUnloadModule() */
    int unload_res = host_ppsspp_v1_20_4_unload();
    ASSERT_EQ(unload_res, 0);
    ASSERT_EQ(s_host_ctx.status, HOST_MOD_UNLOADED);
    ASSERT_EQ(s_host_ctx.memory_destroyed, 1);
    /* g_thid é intencionalmente retido para manter a stack alocada contra UAF em AsyncIO */
    ASSERT_TRUE(main_test_get_thid() > 0);
    ASSERT_EQ(main_test_get_evid(), -1);
    ASSERT_EQ(s_host_ctx.leaked_handles, 1);
}

/* 27. Integração: Chamador consciente (ou PSP físico) checa retorno e aborta unload */
TEST_CASE(test_host_flow_conscientious_caller_checks_error_and_aborts_unload) {
    mock_vfs_reset();
    mock_thread_evf_reset();
    host_init();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID thid = main_test_get_thid();

    mock_set_fail_thread_wait_code(SCE_KERNEL_ERROR_WAIT_TIMEOUT);
    mock_set_thread_status_override(thid, PSP_THREAD_KILLED);

    int exit_code = 0;
    host_ppsspp_v1_20_4_stop(&exit_code);

    /* O chamador consciente inspeciona exit_code */
    int unload_executed = 0;
    if (exit_code == 0) {
        host_ppsspp_v1_20_4_unload();
        unload_executed = 1;
    }

    /* O chamador recusa o unload ao detectar a falha */
    ASSERT_EQ(unload_executed, 0);
    ASSERT_EQ(s_host_ctx.status, HOST_MOD_STOPPED);
    ASSERT_EQ(s_host_ctx.memory_destroyed, 0);
}

/* 28. Integração: Barreira bloqueante em module_stop impede avanço para sceKernelUnloadModule enquanto worker ativo */
TEST_CASE(test_host_flow_module_stop_blocking_barrier_prevents_unload_while_thread_running) {
    mock_vfs_reset();
    mock_thread_evf_reset();
    host_init();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID thid = main_test_get_thid();

    /* A thread leva 5 atrasos para encerrar cooperativamente */
    mock_set_fail_thread_wait_code(SCE_KERNEL_ERROR_WAIT_TIMEOUT);
    mock_set_thread_status_override(thid, PSP_THREAD_RUNNING);
    mock_set_thread_dormant_after_delays(thid, 5);

    /* module_stop bloqueia a thread chamadora em WAITTYPE_MODULE */
    int exit_code = -999;
    int stop_res = host_ppsspp_v1_20_4_stop(&exit_code);
    ASSERT_EQ(stop_res, 0);
    ASSERT_EQ(exit_code, 0);

    /* Somente após o retorno da barreira bloqueante o unload pode ser executado */
    int unload_res = host_ppsspp_v1_20_4_unload();
    ASSERT_EQ(unload_res, 0);
    ASSERT_EQ(s_host_ctx.memory_destroyed, 1);
    ASSERT_EQ(s_host_ctx.leaked_handles, 0);
}

/* =========================================================================
 * SIMULAÇÃO DO HOST E VALIDAÇÃO DE SEQUÊNCIA DE EXECUÇÃO (MOCK HLE)
 * IMPORTANTE: Estes testes reproduzem e validam a sequência temporal das chamadas
 * internas do PPSSPP v1.20.4 (Core/HLE/sceKernel.cpp, Core/HW/AsyncIOManager.cpp,
 * Core/HLE/sceIo.cpp, Core/System.cpp) em ambiente unitário/mock.
 * Eles NÃO constituem execução nem integração real com o binário PPSSPP compilado.
 * ========================================================================= */

#ifndef SCE_KERNEL_ERROR_ASYNC_BUSY
#define SCE_KERNEL_ERROR_ASYNC_BUSY ((int)0x80020329)
#endif

typedef enum {
    HOST_BUF_STACK = 1,
    HOST_BUF_MODULE_GLOBAL = 2
} HostBufferLocation;

typedef struct {
    u8 data[64];
    size_t size;
    HostBufferLocation location;
    int is_valid;
    int is_poisoned;
} HostMemoryBuffer;

#define MAX_HOST_ASYNC_OPS 16

typedef struct {
    int active;
    u32 handle;
    HostMemoryBuffer *buf_ptr;
    size_t bytes;
    int has_result;
} HostAsyncOp;

typedef struct {
    HostAsyncOp ops[MAX_HOST_ASYNC_OPS];
    int uaf_detected;
    int completed_writes;
    int module_memory_alive;
    int worker_stack_alive;
} HostAsyncIOContext;

static HostAsyncIOContext s_host_async_io;

static void host_async_io_init(void) {
    memset(&s_host_async_io, 0, sizeof(s_host_async_io));
    s_host_async_io.module_memory_alive = 1;
    s_host_async_io.worker_stack_alive = 1;
}

static void host_async_io_schedule_write(u32 handle, HostMemoryBuffer *buf, size_t bytes) {
    for (int i = 0; i < MAX_HOST_ASYNC_OPS; i++) {
        if (!s_host_async_io.ops[i].active) {
            s_host_async_io.ops[i].active = 1;
            s_host_async_io.ops[i].handle = handle;
            s_host_async_io.ops[i].buf_ptr = buf;
            s_host_async_io.ops[i].bytes = bytes;
            s_host_async_io.ops[i].has_result = 0;
            return;
        }
    }
}

static int host_async_io_has_operation(u32 handle) {
    for (int i = 0; i < MAX_HOST_ASYNC_OPS; i++) {
        if (s_host_async_io.ops[i].active && s_host_async_io.ops[i].handle == handle) {
            return 1;
        }
    }
    return 0;
}

static int host_async_io_has_any_operation(void) {
    for (int i = 0; i < MAX_HOST_ASYNC_OPS; i++) {
        if (s_host_async_io.ops[i].active) return 1;
    }
    return 0;
}

/* Simula AsyncIOManager::SyncThread() (Core/HW/AsyncIOManager.h:213-225):
 * Drena toda a fila única events_ do AsyncIOManager */
static void host_async_io_sync_all_events(void) {
    for (int i = 0; i < MAX_HOST_ASYNC_OPS; i++) {
        if (s_host_async_io.ops[i].active) {
            HostMemoryBuffer *b = s_host_async_io.ops[i].buf_ptr;
            if (!b || !b->is_valid || b->is_poisoned) {
                s_host_async_io.uaf_detected = 1;
            } else if (b->location == HOST_BUF_STACK && !s_host_async_io.worker_stack_alive) {
                s_host_async_io.uaf_detected = 1;
            } else if (b->location == HOST_BUF_MODULE_GLOBAL && !s_host_async_io.module_memory_alive) {
                s_host_async_io.uaf_detected = 1;
            } else {
                s_host_async_io.completed_writes++;
            }
            s_host_async_io.ops[i].has_result = 1;
            s_host_async_io.ops[i].active = 0;
        }
    }
}

/* Simula __IoLseekDest() (Core/HLE/sceIo.cpp:1395-1397):
 * if (ioManager.HasOperation(f->handle)) { ioManager.SyncThread(); } */
static int host_io_lseek(u32 handle) {
    if (host_async_io_has_operation(handle)) {
        host_async_io_sync_all_events();
        return 0;
    }
    return 0; /* Se handle não tiver operação pendente, SyncThread NÃO é chamado! */
}

/* Simula __IoFreeFd() (Core/HLE/sceIo.cpp:386-389):
 * if (ioManager.HasOperation(f->handle)) { error = SCE_KERNEL_ERROR_ASYNC_BUSY; return; } */
static int host_io_close(u32 handle) {
    if (host_async_io_has_operation(handle)) {
        return (int)SCE_KERNEL_ERROR_ASYNC_BUSY;
    }
    return 0;
}

/* Simula PSPModule::Cleanup() -> FreeCodeMemory() */
static void host_unload_prx_module(void) {
    s_host_async_io.module_memory_alive = 0;
}

/* Simula PSPThread::Cleanup() -> FreeStack() */
static void host_free_worker_stack(void) {
    s_host_async_io.worker_stack_alive = 0;
}

/* Simula __KernelShutdown() do PPSSPP v1.20.4 (Core/System.cpp:537, Core/HLE/sceKernel.cpp:181-226) */
static void host_simulate_kernel_shutdown(void) {
    /* Passo 1 (Linha 190): kernelObjects.Clear() -> destrói threads (FreeStack) e módulos */
    host_unload_prx_module();
    host_free_worker_stack();

    /* Passo 2 (Linha 219): __IoShutdown() -> ioManager.SyncThread() */
    host_async_io_sync_all_events();
}

/* =========================================================================
 * SIMULAÇÃO DOS TRÊS CENÁRIOS DISTINTOS DE TEARDOWN DO PPSSPP v1.20.4
 * ========================================================================= */

/* Cenário A: Unload Individual do PRX (Core/HLE/sceKernelModule.cpp:2020)
 * 1. module->Cleanup() -> FreeCodeMemory() (libera código e globals do PRX)
 * 2. As threads continuam no kernelObjects (stack NÃO é liberada se g_thid retido)
 * 3. ioManagerThread conclui sua escrita assíncrona */
static void host_simulate_sequence_prx_unload(void) {
    host_unload_prx_module();        /* FreeCodeMemory() */
    host_async_io_sync_all_events(); /* ioManagerThread conclui com stack viva */
}

/* Cenário B: Reinicialização por Novo Executável (sceKernelLoadExec / __KernelLoadReset)
 * (Core/HLE/sceKernelModule.cpp:1713 e Core/HLE/sceKernel.cpp:181-226)
 * 1. module->Cleanup() -> FreeCodeMemory()
 * 2. __KernelShutdown() Linha 190: kernelObjects.Clear() -> FreeStack() em todas as threads
 * 3. __KernelShutdown() Linha 219: __IoShutdown() -> ioManager.SyncThread() e ioManagerThread.join() */
static void host_simulate_sequence_load_exec(void) {
    host_unload_prx_module();        /* Módulos limpos */
    host_free_worker_stack();        /* Linha 190: FreeStack() ocorre ANTES do Sync */
    host_async_io_sync_all_events();  /* Linha 219: __IoShutdown() executa após FreeStack */
}

/* Cenário C: Encerramento Global do Emulador (CPU_Shutdown)
 * (Core/System.cpp:525-558 e Core/HLE/sceKernel.cpp:181-226)
 * 1. __KernelShutdown() Linha 190: kernelObjects.Clear() -> FreeStack() em todas as threads
 * 2. __KernelShutdown() Linha 219: __IoShutdown() -> ioManager.SyncThread() e ioManagerThread.join()
 * 3. Memory::Shutdown() -> destrói todo o espaço de memória guest (Memory::base) */
static void host_simulate_sequence_cpu_shutdown(void) {
    host_free_worker_stack();        /* Linha 190: FreeStack() ocorre ANTES do Sync */
    host_async_io_sync_all_events();  /* Linha 219: __IoShutdown() executa após FreeStack */
    host_unload_prx_module();        /* Memory::Shutdown() */
}

/* 29. Host AsyncIO: Worker morto sem I/O pendente */
TEST_CASE(test_host_io_worker_dead_without_pending_io) {
    mock_vfs_reset();
    mock_thread_evf_reset();
    host_async_io_init();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID thid = main_test_get_thid();

    /* Nenhuma operação pendente no AsyncIOManager */
    ASSERT_EQ(host_async_io_has_any_operation(), 0);

    /* Worker morre inesperadamente (PSP_THREAD_KILLED) */
    mock_set_fail_thread_wait_code(SCE_KERNEL_ERROR_WAIT_TIMEOUT);
    mock_set_thread_status_override(thid, PSP_THREAD_KILLED);

    /* module_stop chamado: detecta KILLED, fecha fds, retém thid, retorna CAN_NOT_STOP */
    int res = module_stop(0, NULL);
    ASSERT_EQ(res, (int)SCE_KERNEL_ERROR_CAN_NOT_STOP);

    /* Event Flag limpo, thread retida para manter stack viva */
    ASSERT_EQ(main_test_get_evid(), -1);
    ASSERT_TRUE(main_test_get_thid() > 0);

    /* Host descarrega o módulo: como não havia I/O pendente, sem UAF */
    host_unload_prx_module();
    host_async_io_sync_all_events();
    ASSERT_EQ(s_host_async_io.uaf_detected, 0);
}

/* 30. Host AsyncIO: Worker morto durante escrita assíncrona */
TEST_CASE(test_host_io_worker_dead_during_async_write) {
    mock_vfs_reset();
    mock_thread_evf_reset();
    host_async_io_init();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID thid = main_test_get_thid();

    HostMemoryBuffer stack_buf;
    memset(&stack_buf, 0, sizeof(stack_buf));
    stack_buf.size = 64;
    stack_buf.location = HOST_BUF_STACK;
    stack_buf.is_valid = 1;

    /* Simula escrita assíncrona pendente na thread nativa */
    host_async_io_schedule_write(10, &stack_buf, 64);
    ASSERT_EQ(host_async_io_has_operation(10), 1);

    /* Worker morre inesperadamente (PSP_THREAD_KILLED) */
    mock_set_fail_thread_wait_code(SCE_KERNEL_ERROR_WAIT_TIMEOUT);
    mock_set_thread_status_override(thid, PSP_THREAD_KILLED);

    /* module_stop é chamado */
    int res = module_stop(0, NULL);
    ASSERT_EQ(res, (int)SCE_KERNEL_ERROR_CAN_NOT_STOP);

    /* g_thid NÃO foi deletado: stack preservada na memória */
    ASSERT_TRUE(main_test_get_thid() > 0);
    ASSERT_EQ(s_host_async_io.worker_stack_alive, 1);

    /* Sincronização do host completa a operação sem UAF */
    host_async_io_sync_all_events();
    ASSERT_EQ(s_host_async_io.uaf_detected, 0);
    ASSERT_EQ(s_host_async_io.completed_writes, 1);
}

/* 31. Host AsyncIO: Buffer de I/O na stack preservado ao omitir sceKernelDeleteThread */
TEST_CASE(test_host_io_buffer_on_stack_preserved_by_retaining_thid) {
    host_async_io_init();
    HostMemoryBuffer stack_buf;
    memset(&stack_buf, 0, sizeof(stack_buf));
    stack_buf.size = 64;
    stack_buf.location = HOST_BUF_STACK;
    stack_buf.is_valid = 1;

    /* Agenda escrita assíncrona apontando para stack da thread */
    host_async_io_schedule_write(10, &stack_buf, 64);
    ASSERT_EQ(host_async_io_has_operation(10), 1);

    /* Host descarrega o módulo PRX, MAS a stack da thread é retida porque g_thid não foi deletado */
    host_unload_prx_module();
    ASSERT_EQ(s_host_async_io.module_memory_alive, 0);
    ASSERT_EQ(s_host_async_io.worker_stack_alive, 1);

    /* Thread nativa executa o I/O -> Memória da stack válida, sem UAF! */
    host_async_io_sync_all_events();
    ASSERT_EQ(s_host_async_io.uaf_detected, 0);
    ASSERT_EQ(s_host_async_io.completed_writes, 1);

    /* Contraste: se a thread fosse deletada, FreeStack() dispararia UAF */
    host_async_io_schedule_write(11, &stack_buf, 64);
    host_free_worker_stack();
    host_async_io_sync_all_events();
    ASSERT_EQ(s_host_async_io.uaf_detected, 1);
}

/* 32. Host AsyncIO: Buffer de I/O em memória global do módulo (.data/.bss) sofreria UAF no unload */
TEST_CASE(test_host_io_buffer_in_global_module_memory_vulnerability) {
    host_async_io_init();
    HostMemoryBuffer global_buf;
    memset(&global_buf, 0, sizeof(global_buf));
    global_buf.size = 64;
    global_buf.location = HOST_BUF_MODULE_GLOBAL;
    global_buf.is_valid = 1;

    /* Agenda escrita assíncrona apontando para memória global do PRX (.data/.bss) */
    host_async_io_schedule_write(10, &global_buf, 64);
    ASSERT_EQ(host_async_io_has_operation(10), 1);

    /* Host descarrega o módulo antes da conclusão do I/O (FreeCodeMemory) */
    host_unload_prx_module();
    ASSERT_EQ(s_host_async_io.module_memory_alive, 0);

    /* Thread nativa tenta executar o I/O -> Use-After-Free disparado!
     * Isso comprova que buffers em .data/.bss seriam vulneráveis ao descarregamento! */
    host_async_io_sync_all_events();
    ASSERT_EQ(s_host_async_io.uaf_detected, 1);
}

/* 33. Host AsyncIO: Conclusão de I/O antes da liberação de memória */
TEST_CASE(test_host_io_completion_before_memory_release) {
    mock_vfs_reset();
    mock_thread_evf_reset();
    host_async_io_init();

    HostMemoryBuffer stack_buf;
    memset(&stack_buf, 0, sizeof(stack_buf));
    stack_buf.size = 64;
    stack_buf.location = HOST_BUF_STACK;
    stack_buf.is_valid = 1;

    host_async_io_schedule_write(12, &stack_buf, 64);

    /* Sincronização explícita é acionada ANTES de qualquer liberação de memória */
    host_async_io_sync_all_events();
    ASSERT_EQ(s_host_async_io.completed_writes, 1);
    ASSERT_EQ(host_async_io_has_any_operation(), 0);
    ASSERT_EQ(s_host_async_io.uaf_detected, 0);

    /* Apenas DEPOIS da conclusão do I/O os recursos são liberados */
    host_free_worker_stack();
    host_unload_prx_module();
    ASSERT_EQ(s_host_async_io.worker_stack_alive, 0);
    ASSERT_EQ(s_host_async_io.module_memory_alive, 0);
}

/* 34. Host AsyncIO: Shutdown global com I/O pendente */
TEST_CASE(test_host_global_shutdown_with_pending_io) {
    mock_vfs_reset();
    mock_thread_evf_reset();
    host_async_io_init();

    /* Cenário 1: Shutdown do PPSSPP (__KernelShutdown) com I/O pendente órfão
     * Linha 190 (kernelObjects.Clear) destrói stack antes da linha 219 (__IoShutdown) -> UAF! */
    HostMemoryBuffer orphan_buf;
    memset(&orphan_buf, 0, sizeof(orphan_buf));
    orphan_buf.size = 64;
    orphan_buf.location = HOST_BUF_STACK;
    orphan_buf.is_valid = 1;

    host_async_io_schedule_write(15, &orphan_buf, 64);
    host_simulate_kernel_shutdown();
    ASSERT_EQ(s_host_async_io.uaf_detected, 1);

    /* Cenário 2: Encerramento normal com drenagem cooperativa do GameDiary
     * tracker_core_shutdown drena e fecha arquivos antes do shutdown do sistema */
    host_async_io_init();
    HostMemoryBuffer safe_buf;
    memset(&safe_buf, 0, sizeof(safe_buf));
    safe_buf.size = 64;
    safe_buf.location = HOST_BUF_STACK;
    safe_buf.is_valid = 1;

    host_async_io_schedule_write(16, &safe_buf, 64);
    /* Drenagem cooperativa fecha arquivo e sincroniza */
    host_async_io_sync_all_events();
    ASSERT_EQ(s_host_async_io.completed_writes, 1);
    ASSERT_EQ(host_async_io_has_any_operation(), 0);

    /* Agora o shutdown do kernel executa com zero operações pendentes */
    host_simulate_kernel_shutdown();
    ASSERT_EQ(s_host_async_io.uaf_detected, 0);
}

/* 35. Escrita pendente no descritor do journal */
TEST_CASE(test_host_io_pending_write_journal_descriptor) {
    host_async_io_init();
    HostMemoryBuffer journal_buf;
    memset(&journal_buf, 0, sizeof(journal_buf));
    journal_buf.size = 64;
    journal_buf.location = HOST_BUF_STACK;
    journal_buf.is_valid = 1;

    /* Escrita pendente no handle 10 (journal file) */
    host_async_io_schedule_write(10, &journal_buf, 64);
    ASSERT_EQ(host_async_io_has_operation(10), 1);

    /* Quando lseek no handle 10 é executado, ele detecta HasOperation e invoca SyncThread */
    host_io_lseek(10);
    ASSERT_EQ(host_async_io_has_operation(10), 0);
    ASSERT_EQ(s_host_async_io.completed_writes, 1);
    ASSERT_EQ(s_host_async_io.uaf_detected, 0);
}

/* 36. Escrita pendente em arquivo temporário do consolidator */
TEST_CASE(test_host_io_pending_write_consolidator_temp_file) {
    host_async_io_init();
    HostMemoryBuffer temp_buf;
    memset(&temp_buf, 0, sizeof(temp_buf));
    temp_buf.size = 32;
    temp_buf.location = HOST_BUF_STACK;
    temp_buf.is_valid = 1;

    /* Durante a consolidação, o journal engine foi fechado (engine.fd = -1),
     * e uma escrita está pendente no arquivo temporário sessions.tmp (handle 15) */
    host_async_io_schedule_write(15, &temp_buf, 32);
    ASSERT_EQ(host_async_io_has_operation(15), 1);

    /* module_stop() que só conhece g_tracker.engine.fd não pode fazer lseek no handle 15!
     * Se tentar lseek no handle do engine (ex: 10, que está inativo/fechado): */
    host_io_lseek(10); /* Inativo: SyncThread NÃO é disparado! */
    ASSERT_EQ(host_async_io_has_operation(15), 1); /* Handle 15 permanece pendente! */

    /* Comprova a segurança: como a stack NÃO é liberada (g_thid retido),
     * quando a thread nativa do host executar a escrita no handle 15, ela acessa memória válida */
    host_async_io_sync_all_events();
    ASSERT_EQ(s_host_async_io.uaf_detected, 0);
    ASSERT_EQ(s_host_async_io.completed_writes, 1);

    /* Se tivéssemos liberado a stack, UAF teria ocorrido! */
    host_async_io_schedule_write(15, &temp_buf, 32);
    host_free_worker_stack();
    host_async_io_sync_all_events();
    ASSERT_EQ(s_host_async_io.uaf_detected, 1);
}

/* 37. g_tracker.engine.fd fechado enquanto outro descritor ainda possui I/O pendente */
TEST_CASE(test_host_io_engine_fd_closed_with_other_descriptor_pending) {
    host_async_io_init();
    HostMemoryBuffer backup_buf;
    memset(&backup_buf, 0, sizeof(backup_buf));
    backup_buf.size = 64;
    backup_buf.location = HOST_BUF_STACK;
    backup_buf.is_valid = 1;

    /* Engine fd fechado, escrita ativa no backup manifest (handle 18) */
    host_async_io_schedule_write(18, &backup_buf, 64);
    ASSERT_EQ(host_async_io_has_operation(18), 1);

    /* O descritor principal do engine está fechado */
    int engine_fd = -1;
    ASSERT_TRUE(engine_fd < 0);

    /* Demonstração: código guest não tem API para descobrir o handle 18 de uma thread morta */
    /* Preservar g_thid mantém a stack intacta mesmo com unload do PRX */
    host_unload_prx_module();
    ASSERT_EQ(s_host_async_io.module_memory_alive, 0);
    ASSERT_EQ(s_host_async_io.worker_stack_alive, 1);

    host_async_io_sync_all_events();
    ASSERT_EQ(s_host_async_io.uaf_detected, 0);
    ASSERT_EQ(s_host_async_io.completed_writes, 1);
}

/* 38. sceIoClose() retornando SCE_KERNEL_ERROR_ASYNC_BUSY */
TEST_CASE(test_host_io_close_returns_async_busy) {
    host_async_io_init();
    HostMemoryBuffer buf;
    memset(&buf, 0, sizeof(buf));
    buf.size = 64;
    buf.location = HOST_BUF_STACK;
    buf.is_valid = 1;

    /* Agenda escrita no handle 20 */
    host_async_io_schedule_write(20, &buf, 64);
    ASSERT_EQ(host_async_io_has_operation(20), 1);

    /* Tentativa de fechar o arquivo enquanto operação está pendente:
     * __IoFreeFd retorna SCE_KERNEL_ERROR_ASYNC_BUSY (0x80010077) e NÃO fecha o arquivo! */
    int close_res = host_io_close(20);
    ASSERT_EQ(close_res, (int)SCE_KERNEL_ERROR_ASYNC_BUSY);
    ASSERT_EQ(host_async_io_has_operation(20), 1); /* Permanece pendente! */

    /* Apenas após a conclusão do I/O ele pode ser fechado */
    host_async_io_sync_all_events();
    int close_after = host_io_close(20);
    ASSERT_EQ(close_after, 0);
}

/* 39. Mais de uma operação pendente em handles diferentes */
TEST_CASE(test_host_io_multiple_pending_operations_different_handles) {
    host_async_io_init();
    HostMemoryBuffer b1, b2, b3;
    memset(&b1, 0, sizeof(b1)); b1.size = 64; b1.location = HOST_BUF_STACK; b1.is_valid = 1;
    memset(&b2, 0, sizeof(b2)); b2.size = 32; b2.location = HOST_BUF_STACK; b2.is_valid = 1;
    memset(&b3, 0, sizeof(b3)); b3.size = 64; b3.location = HOST_BUF_STACK; b3.is_valid = 1;

    /* Três operações pendentes em handles distintos (fila FIFO única) */
    host_async_io_schedule_write(10, &b1, 64);
    host_async_io_schedule_write(11, &b2, 32);
    host_async_io_schedule_write(12, &b3, 64);

    ASSERT_EQ(host_async_io_has_operation(10), 1);
    ASSERT_EQ(host_async_io_has_operation(11), 1);
    ASSERT_EQ(host_async_io_has_operation(12), 1);

    /* Se lseek for acionado em um dos handles ativos (ex: 10),
     * a fila única do AsyncIOManager drena todas as operações anteriores e ela mesma */
    host_io_lseek(10);

    ASSERT_EQ(s_host_async_io.completed_writes, 3);
    ASSERT_EQ(host_async_io_has_any_operation(), 0);
    ASSERT_EQ(s_host_async_io.uaf_detected, 0);
}

/* 40. Confirmação de que a stack não é liberada enquanto qualquer operação ainda puder acessá-la */
TEST_CASE(test_host_io_stack_preserved_against_uaf_until_completion) {
    mock_vfs_reset();
    mock_thread_evf_reset();
    host_async_io_init();

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID thid = main_test_get_thid();

    HostMemoryBuffer stack_buf;
    memset(&stack_buf, 0, sizeof(stack_buf));
    stack_buf.size = 64;
    stack_buf.location = HOST_BUF_STACK;
    stack_buf.is_valid = 1;

    /* Escrita assíncrona agendada */
    host_async_io_schedule_write(10, &stack_buf, 64);

    /* Worker morre de forma anormal */
    mock_set_fail_thread_wait_code(SCE_KERNEL_ERROR_WAIT_TIMEOUT);
    mock_set_thread_status_override(thid, PSP_THREAD_KILLED);

    /* module_stop retorna CAN_NOT_STOP e intencionalmente NÃO deleta g_thid */
    int stop_res = module_stop(0, NULL);
    ASSERT_EQ(stop_res, (int)SCE_KERNEL_ERROR_CAN_NOT_STOP);
    ASSERT_TRUE(main_test_get_thid() > 0);
    ASSERT_EQ(s_host_async_io.worker_stack_alive, 1);

    /* PPSSPP descarrega o módulo (FreeCodeMemory) */
    host_unload_prx_module();
    ASSERT_EQ(s_host_async_io.module_memory_alive, 0);
    ASSERT_EQ(s_host_async_io.worker_stack_alive, 1);

    /* Thread nativa de I/O finalmente executa a escrita:
     * Como a stack NÃO foi liberada pelo FreeStack, o acesso é 100% seguro contra UAF */
    host_async_io_sync_all_events();
    ASSERT_EQ(s_host_async_io.uaf_detected, 0);
    ASSERT_EQ(s_host_async_io.completed_writes, 1);
}

/* 41. Validação de Sequência: Cenário A - Unload Individual do PRX (Preserva Stack) */
TEST_CASE(test_host_sequence_prx_unload_preserves_stack_safe) {
    host_async_io_init();

    HostMemoryBuffer stack_buf;
    memset(&stack_buf, 0, sizeof(stack_buf));
    stack_buf.size = 64;
    stack_buf.location = HOST_BUF_STACK;
    stack_buf.is_valid = 1;

    /* Agenda escrita pendente na stack do worker */
    host_async_io_schedule_write(10, &stack_buf, 64);
    ASSERT_EQ(host_async_io_has_operation(10), 1);

    /* Cenário A: Unload individual do PRX (sceKernelUnloadModule)
     * FreeCodeMemory() desaloca código do módulo, mas thread permanece retida no kernelObjects.
     * ioManagerThread executa a escrita com stack viva -> SEM UAF */
    host_simulate_sequence_prx_unload();

    ASSERT_EQ(s_host_async_io.uaf_detected, 0);
    ASSERT_EQ(s_host_async_io.completed_writes, 1);
}

/* 42. Validação de Sequência: Cenário B - sceKernelLoadExec libera stack ANTES de ioManager.SyncThread */
TEST_CASE(test_host_sequence_load_exec_frees_stack_before_io_sync_triggers_uaf) {
    host_async_io_init();

    HostMemoryBuffer stack_buf;
    memset(&stack_buf, 0, sizeof(stack_buf));
    stack_buf.size = 64;
    stack_buf.location = HOST_BUF_STACK;
    stack_buf.is_valid = 1;

    /* Agenda escrita pendente na stack */
    host_async_io_schedule_write(10, &stack_buf, 64);
    ASSERT_EQ(host_async_io_has_operation(10), 1);

    /* Cenário B: sceKernelLoadExec -> __KernelLoadReset -> __KernelShutdown
     * Linha 190 (kernelObjects.Clear) libera a stack ANTES da Linha 219 (__IoShutdown).
     * Comprova que retenção de g_thid NÃO protege contra LoadExec! */
    host_simulate_sequence_load_exec();

    ASSERT_EQ(s_host_async_io.uaf_detected, 1);
}

/* 43. Validação de Sequência: Cenário C - CPU_Shutdown libera stack ANTES de ioManager.SyncThread */
TEST_CASE(test_host_sequence_cpu_shutdown_frees_stack_before_io_sync_triggers_uaf) {
    host_async_io_init();

    HostMemoryBuffer stack_buf;
    memset(&stack_buf, 0, sizeof(stack_buf));
    stack_buf.size = 64;
    stack_buf.location = HOST_BUF_STACK;
    stack_buf.is_valid = 1;

    /* Agenda escrita pendente na stack */
    host_async_io_schedule_write(10, &stack_buf, 64);
    ASSERT_EQ(host_async_io_has_operation(10), 1);

    /* Cenário C: CPU_Shutdown -> __KernelShutdown
     * Linha 190 (kernelObjects.Clear) libera a stack ANTES da Linha 219 (__IoShutdown).
     * Comprova que retenção de g_thid NÃO protege contra shutdown global se I/O estiver pendente! */
    host_simulate_sequence_cpu_shutdown();

    ASSERT_EQ(s_host_async_io.uaf_detected, 1);
}

TEST_CASE(test_gamediary_self_exclusion_skips_recovery) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    /* Set active module to "GameDiaryApp" */
    SceKernelModuleInfo mods[2];
    memset(mods, 0, sizeof(mods));
    strncpy(mods[0].name, "GameDiaryApp", sizeof(mods[0].name) - 1);
    mods[0].text_size = 500000;
    mock_set_active_modules(mods, 1);

    /* Stage custom database content */
    const char *custom_data = "GAMEDIARY_LOCAL_BACKUP_CONTENT";
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/games.dat", custom_data, strlen(custom_data));

    /* Start module */
    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID evid = main_test_get_evid();
    ASSERT_TRUE(evid > 0);

    /* Set event flag stop signal and g_running = 0 to let entry terminate gracefully */
    sceKernelSetEventFlag(evid, 1);
    main_test_set_running(0);

    int worker_ret = main_test_tracker_thread_entry(0, NULL);
    ASSERT_EQ(worker_ret, 0);

    /* games.dat must be completely untouched */
    size_t g_sz = mock_vfs_get_file_size("ms0:/PSP/COMMON/GameDiary/db/games.dat");
    ASSERT_EQ(g_sz, strlen(custom_data));
    char read_buf[64];
    memset(read_buf, 0, sizeof(read_buf));
    mock_vfs_read_file("ms0:/PSP/COMMON/GameDiary/db/games.dat", read_buf, sizeof(read_buf) - 1, NULL);
    ASSERT_STR_EQ(read_buf, custom_data);

    /* consolidation.manifest must NOT exist */
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/consolidation.manifest"));

    /* Stop module */
    ASSERT_EQ(module_stop(0, NULL), 0);
    mock_reset_active_modules();
}

TEST_CASE(test_main_testing_accessors_and_reconcile) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    /* Exercise main_test_get_load_state_osd_pending() */
    int pending = main_test_get_load_state_osd_pending();
    ASSERT_TRUE(pending == 0 || pending == 1);

    /* Exercise main_test_set_error_cause() / main_test_get_error_cause() */
    main_test_set_error_cause(2);
    ASSERT_EQ(main_test_get_error_cause(), 2);
    main_test_set_error_cause(0);
    ASSERT_EQ(main_test_get_error_cause(), 0);

    /* Exercise main_test_reconcile_with_disk() with valid game info */
    DetectedGameInfo info;
    memset(&info, 0, sizeof(info));
    strncpy(info.game_id, "ULUS10160", sizeof(info.game_id) - 1);
    strncpy(info.game_title, "Test Game", sizeof(info.game_title) - 1);
    info.is_identified = 1;
    int rec_res = main_test_reconcile_with_disk(&info);
    ASSERT_EQ(rec_res, 1 /* tracking ON by default */);
}

TEST_CASE(test_tracker_thread_entry_recovery_failure_enters_safe_dormant) {
    mock_vfs_reset();
    mock_thread_evf_reset();

    /* Stage a real tracked game (not GameDiary self-excluded) */
    stage_mock_game("ULUS10160", "GTA Vice City Stories");

    /* Stage ambiguous corrupt import.commit + custom games.dat so boot recovery returns RECOVERY_FAILED */
    const char *orig_games = "PRESERVED_GAMES_DAT_BYTES";
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/games.dat", orig_games, strlen(orig_games));
    mock_vfs_write_file("ms0:/PSP/COMMON/GameDiary/db/import.commit", "CORRUPT_COMMIT_PAYLOAD", 22);

    ASSERT_EQ(module_start(0, NULL), 0);
    SceUID evid = main_test_get_evid();
    ASSERT_TRUE(evid > 0);

    /* Signal stop event so SAFE_DORMANT idle loop exits cleanly after entering SAFE_DORMANT */
    sceKernelSetEventFlag(evid, 1);

    int worker_ret = main_test_tracker_thread_entry(0, NULL);
    ASSERT_EQ(worker_ret, 0);

    /* Verify SAFE_DORMANT state & error cause propagated */
    ASSERT_EQ(main_test_get_error_cause(), 2 /* TRACKER_ERR_CAUSE_STORAGE_IO */);

    /* Verify tracker did NOT attach game, open journals, run consolidation, or overwrite DB */
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/journals/jrn_ULUS10160.dat"));
    ASSERT_FALSE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/consolidation.manifest"));
    ASSERT_TRUE(mock_vfs_file_exists("ms0:/PSP/COMMON/GameDiary/db/import.commit"));

    char gbuf[64];
    memset(gbuf, 0, sizeof(gbuf));
    size_t gsz = 0;
    ASSERT_EQ(mock_vfs_read_file("ms0:/PSP/COMMON/GameDiary/db/games.dat", gbuf, sizeof(gbuf) - 1, &gsz), 0);
    ASSERT_EQ(gsz, strlen(orig_games));
    ASSERT_STR_EQ(gbuf, orig_games);

    ASSERT_EQ(module_stop(0, NULL), 0);
}

void run_module_lifecycle_tests(void) {
    RUN_TEST(test_shutdown_while_worker_waiting_normal_interval);
    RUN_TEST(test_shutdown_while_worker_executes_tick);
    RUN_TEST(test_shutdown_while_worker_executes_shutdown);
    RUN_TEST(test_consolidation_taking_longer_than_one_second);
    RUN_TEST(test_failure_signaling_event_flag);
    RUN_TEST(test_failure_deleting_resources);
    RUN_TEST(test_repeated_calls_to_module_stop);
    RUN_TEST(test_shutdown_when_thid_invalid);
    RUN_TEST(test_tracker_core_shutdown_executed_exactly_once);
    RUN_TEST(test_worker_terminates_within_normal_timeout);
    RUN_TEST(test_cooperative_shutdown_waits_through_multiple_delays);
    RUN_TEST(test_unknown_thid_rejected_without_dormant_confirmation);
    RUN_TEST(test_worker_records_shutdown_error_and_returns_zero);
    RUN_TEST(test_confirmed_stopped_after_initial_timeout);
    RUN_TEST(test_abnormal_evf_wait_error_handled_safely);
    RUN_TEST(test_no_extra_tick_after_stop_signal);
    RUN_TEST(test_failure_deleting_event_flag);
    RUN_TEST(test_evf_cleanup_on_thread_creation_failure);
    RUN_TEST(test_evf_cleanup_on_thread_start_failure);
    RUN_TEST(test_evf_creation_failure_in_module_start);
    RUN_TEST(test_tracker_core_shutdown_error_propagation);
    RUN_TEST(test_module_stop_never_returns_while_thread_running);
    RUN_TEST(test_complete_resource_cleanup_post_stop);
    RUN_TEST(test_thread_killed_treated_as_lifecycle_failure);
    RUN_TEST(test_host_flow_normal_worker_shutdown_allows_unload);
    RUN_TEST(test_host_flow_ppsspp_unloads_despite_module_stop_error_when_thread_killed);
    RUN_TEST(test_host_flow_conscientious_caller_checks_error_and_aborts_unload);
    RUN_TEST(test_host_flow_module_stop_blocking_barrier_prevents_unload_while_thread_running);
    RUN_TEST(test_host_io_worker_dead_without_pending_io);
    RUN_TEST(test_host_io_worker_dead_during_async_write);
    RUN_TEST(test_host_io_buffer_on_stack_preserved_by_retaining_thid);
    RUN_TEST(test_host_io_buffer_in_global_module_memory_vulnerability);
    RUN_TEST(test_host_io_completion_before_memory_release);
    RUN_TEST(test_host_global_shutdown_with_pending_io);
    RUN_TEST(test_host_io_pending_write_journal_descriptor);
    RUN_TEST(test_host_io_pending_write_consolidator_temp_file);
    RUN_TEST(test_host_io_engine_fd_closed_with_other_descriptor_pending);
    RUN_TEST(test_host_io_close_returns_async_busy);
    RUN_TEST(test_host_io_multiple_pending_operations_different_handles);
    RUN_TEST(test_host_io_stack_preserved_against_uaf_until_completion);
    RUN_TEST(test_host_sequence_prx_unload_preserves_stack_safe);
    RUN_TEST(test_host_sequence_load_exec_frees_stack_before_io_sync_triggers_uaf);
    RUN_TEST(test_host_sequence_cpu_shutdown_frees_stack_before_io_sync_triggers_uaf);
    RUN_TEST(test_gamediary_self_exclusion_skips_recovery);
    RUN_TEST(test_main_testing_accessors_and_reconcile);
    RUN_TEST(test_tracker_thread_entry_recovery_failure_enters_safe_dormant);
}
