#pragma once

// --- 프로젝트 헤더 --- //
#include "Camera.h"
#include "Engine.h"
#include "ImageView.h"
#include "Layer.h"
#include "PanVelocity.h"
#include "ROI.h"
#include "TexturePoolTypes.h"
#include "UI/ContextMenu.h"
#include "UniqueHandle.h"

// --- Windows · Direct3D --- //
#include <d3d11.h>      // for ID3D11Texture2D
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

// --- 표준 라이브러리 --- //
#include <array>      // for std::array
#include <atomic>     // for std::atomic
#include <cstddef>    // for std::size_t
#include <cstdint>    // for std::uint8_t, std::uint64_t
#include <memory>     // for std::unique_ptr, std::shared_ptr
#include <mutex>      // for std::mutex
#include <optional>   // for std::optional
#include <span>       // for std::span
#include <stop_token> // for std::stop_token
#include <thread>     // for std::jthread
#include <variant>    // for std::variant, std::monostate, std::get
#include <vector>     // for std::vector

namespace D3D11ImageView
{
    // DLL 내부 클래스다. 상태와 자원 수명은 이 클래스에서만 관리한다.
    class ImageView_Impl
    {
    public:
        // --- 생성 · 소멸 --- //
        ImageView_Impl() = default;
        ~ImageView_Impl() noexcept;

        ImageView_Impl(const ImageView_Impl&) = delete;
        ImageView_Impl& operator=(const ImageView_Impl&) = delete;
        ImageView_Impl(ImageView_Impl&&) = delete;
        ImageView_Impl& operator=(ImageView_Impl&&) = delete;

        // --- 윈도우 · 상태 조회 --- //
        [[nodiscard]] HRESULT Create(HWND parent, const RECT& bounds, bool enableInput);
        HRESULT Destroy() noexcept;
        HRESULT SetBounds(const RECT& bounds) noexcept;
        [[nodiscard]] HWND GetWindow() const noexcept;
        [[nodiscard]] HRESULT GetLastResult() const noexcept;
        // 복구 가능한 비동기 명령의 마지막 실패만 반환하고 S_OK로 초기화한다.
        // 명령 완료를 기다리지 않으며 동기 명령의 오류는 호출자에게 직접 전달한다.
        [[nodiscard]] HRESULT ConsumeLastCommandError() noexcept;
        [[nodiscard]] std::uint64_t GetPresentedFrameCount() const noexcept;
        HRESULT SetRenderErrorCallback(RenderErrorCallback callback, void* userData) noexcept;

        // --- 단일 이미지 입력 --- //
        HRESULT SetImageTexture(ID3D11Texture2D* texture);
        HRESULT SetImageSharedTexture(HANDLE sharedHandle, UINT64 acquireKey, UINT64 releaseKey);
        HRESULT SetCpuLodBudgetBytes(std::optional<std::uint64_t> bytes) noexcept;
        HRESULT SetImageBGRA8(
            UINT width,
            UINT height,
            UINT stride,
            std::span<const std::uint8_t> pixels);
        HRESULT SetImageGray8(
            UINT width,
            UINT height,
            UINT stride,
            std::span<const std::uint8_t> pixels);
        HRESULT ClearImage() noexcept;

        // --- 공유 텍스처 풀 --- //
        [[nodiscard]] HRESULT RegisterTexturePool(
            TextureHandleKind kind,
            std::span<const TexturePoolSlot> slots,
            FrameReturnedCallback onFrameReturned,
            void* userData,
            std::uint64_t& poolGeneration);
        [[nodiscard]] HRESULT SubmitTextureFrame(const SharedFrameId& frame);
        [[nodiscard]] HRESULT UnregisterTexturePool(std::uint64_t poolGeneration);

        // 풀 해제 실패 시 제어 스레드에서만 호출한다. 렌더 콜백 종료까지 기다리며 HWND는 유지한다.
        // UI·렌더 스레드에서 호출하거나 Create/Destroy와 동시에 호출하지 않는다.
        void AbortRendering(HRESULT failure) noexcept;

        // --- 레이어 · 표시 --- //
        [[nodiscard]] HRESULT AddLayer(std::unique_ptr<Layer> layer);
        HRESULT SetImageVisible(bool visible) noexcept;

        // --- 이미지 파일 --- //
        // UI 스레드에서 호출한다. S_OK는 접수, S_FALSE는 대화상자 취소다.
        // 완료 콜백은 UI 스레드에서 실행한다. 창 파괴 시 작업을 중단하고 콜백을 생략한다.
        [[nodiscard]] HRESULT OpenImage(const wchar_t* path);
        [[nodiscard]] HRESULT SaveImage(const wchar_t* path);
        [[nodiscard]] HRESULT ShowOpenImageDialog();
        [[nodiscard]] HRESULT ShowSaveImageDialog();
        [[nodiscard]] bool IsFileOperationRunning() const noexcept;
        [[nodiscard]] HRESULT GetLastFileResult() const noexcept;
        [[nodiscard]] HRESULT SetImageDecodeLimit(std::uint64_t bytes);
        [[nodiscard]] HRESULT SetImageFileCallback(ImageFileCallback callback, void* userData);

        // --- 십자선 --- //
        [[nodiscard]] HRESULT SetCrosshairEnabled(bool enabled);
        [[nodiscard]] HRESULT SetCrosshairColor(D2D1_COLOR_F color);
        [[nodiscard]] bool IsCrosshairEnabled() const noexcept;

        // --- 컨텍스트 메뉴 --- //
        [[nodiscard]] HRESULT SetContextMenuEnabled(bool enabled);

        // 기본 항목 뒤에 최대 8개를 등록한다. 빈 목록은 등록 해제다.
        // ID는 0이 아닌 고유값, 이름은 UTF-16 63자까지 복사한다.
        // 콜백은 UI 스레드에서 실행된다. userData는 교체·해제 또는 창 파괴까지 유지한다.
        [[nodiscard]] HRESULT SetContextMenuItems(
            std::span<const ContextMenuItem> items,
            ContextMenuCallback callback = nullptr,
            void* userData = nullptr);

        // --- ROI 목록 관리 --- //
        [[nodiscard]] HRESULT AddROI(const ROIInput& input);
        [[nodiscard]] HRESULT UpdateROI(const ROIInput& input);
        [[nodiscard]] HRESULT RemoveROI(ROIId id);
        [[nodiscard]] HRESULT ClearROIs();
        [[nodiscard]] HRESULT SetSelectedROI(ROIId id);
        [[nodiscard]] HRESULT GetSelectedROI(ROIId& id);

        // 편집은 기본적으로 꺼져 있다. 외부 목록 변경 시 편집 이력을 비운다.
        [[nodiscard]] HRESULT SetROIEditMode(ROIEditMode mode);
        [[nodiscard]] HRESULT SetROIChangeCallback(ROIVisitor callback, void* userData);
        [[nodiscard]] HRESULT QueryROI(
            ROIQuery query,
            ROIId id,
            ROIVisitor callback,
            void* userData);

        // --- 카메라 · 애니메이션 --- //
        HRESULT FitImage() noexcept;
        HRESULT ActualSize() noexcept;
        HRESULT ZoomAt(Point2D viewPoint, double factor) noexcept;
        HRESULT PanBy(Point2D viewDelta) noexcept;
        HRESULT SetZoomAnimationEnabled(bool enabled) noexcept;
        HRESULT SetPanInertiaEnabled(bool enabled) noexcept;

        // --- 렌더 요청 --- //
        HRESULT RequestRender() noexcept;

    private:
        // --- 내부 상수 --- //
        static inline const wchar_t ModuleAnchor = L'V';
        static constexpr UINT InitialCommandCapacity = 256;

        // --- 풀 등록 데이터 --- //
        // 등록 요청 한 번을 위해 전달하고 RegisterTexturePool 에서 초기화되는 임시 객체
        // 최종적으로 shared texture 는 ImageLayer 가 소유한다.
        struct TexturePoolRegistration
        {
            std::uint64_t m_poolGeneration = 0;

            TextureHandleKind m_kind = TextureHandleKind::Nt;

            // NT 핸들은 복제하고 Legacy 핸들은 동기 등록 중에만 빌린다.
            std::vector<TexturePoolSlot> m_slots;

            // 슬롯 정보와 별개로 복제 핸들의 수명만 관리한다.
            std::vector<UniqueHandle> m_handles;
        };

        // --- 렌더 명령 · 동기 완료 데이터 --- //
        struct RenderCommandCompletion
        {
            UniqueHandle m_event;
            DWORD m_renderThreadId = 0; // 대기 진단용 접수 시점의 스레드 ID

            // 렌더 스레드가 기록하고, 호출자는 완료 신호 이후 읽는다.
            HRESULT m_result = E_PENDING;

            // UI는 완료 이벤트를 받은 뒤 선택 조회 결과를 읽는다.
            ROIId m_selectedROIId = InvalidROIId;
            SharedImage m_original;
        };

        struct RenderCommand
        {
            enum class Type
            {
                Resize,
                FitImage,
                ActualSize,
                ZoomAt,
                PanBy,
                StartPanInertia,
                StopAnimation,
                SetZoomAnimationEnabled,
                SetPanInertiaEnabled,
                SetCpuLodBudget,
                GetOriginalImage,
                SetImage,
                SetImageTexture,
                SetImageSharedTexture,
                RegisterTexturePool,
                SubmitTextureFrame,
                UnregisterTexturePool,
                ClearImage,
                SetImageVisible,
                ToggleImageVisible,
                AddLayer,
                AddROI,
                UpdateROI,
                RemoveROI,
                ClearROIs,
                SetSelectedROI,
                GetSelectedROI,
                SelectROIAt,
                QueryROI,
                SetROIEditMode,
                SetROIChangeCallback,
                EditROI,
                Inspector,
                Crosshair,
                MenuInput
            };

            struct ControlData
            {
                std::optional<std::uint64_t> m_cpuLodBudget;
                UINT m_width = 0;
                UINT m_height = 0;
                bool m_enabled = false;
            };

            struct MotionData
            {
                // 명령에 따라 위치, 이동량 또는 관성 속도를 전달한다.
                Point2D m_point{};
                double m_factor = 1.0;
                double m_dpiScale = 1.0;
                EditAction m_action = EditAction::Cancel;
            };

            struct TextureData
            {
                Microsoft::WRL::ComPtr<ID3D11Texture2D> m_texture;
                UniqueHandle m_sharedHandle;
                UINT64 m_acquireKey = 0;
                UINT64 m_releaseKey = 0;
            };

            struct PoolData
            {
                std::unique_ptr<TexturePoolRegistration> m_registration;
                std::uint64_t m_generation = 0;
            };

            struct FrameData
            {
                SharedFrameId m_frame{};
                FrameReturnedCallback m_callback = nullptr;
                void* m_userData = nullptr;
            };

            struct ROIData
            {
                std::unique_ptr<ROIInfo> m_item;
                ROIId m_id = InvalidROIId;
                ROIVisitor m_visitor = nullptr;
                void* m_userData = nullptr;
                ROIQuery m_query = ROIQuery::Single;
                ROIEditMode m_mode = ROIEditMode::Select;
            };

            struct OverlayData
            {
                Point2D m_point{};
                D2D1_COLOR_F m_color{};
                std::unique_ptr<UI::MenuLayout> m_layout;
                UI::MenuAction m_action = UI::MenuAction::Close;
                int m_index = -1;
            };

            // 명령 종류와 활성 데이터를 한 곳에서 결정한다. 인자가 없으면 monostate를 유지한다.
            explicit RenderCommand(Type type) : m_type(type)
            {
                switch (type)
                {
                case Type::Resize:
                case Type::SetZoomAnimationEnabled:
                case Type::SetPanInertiaEnabled:
                case Type::SetCpuLodBudget:
                case Type::SetImageVisible:
                    m_data.emplace<ControlData>();
                    break;

                case Type::ZoomAt:
                case Type::PanBy:
                case Type::StartPanInertia:
                case Type::SelectROIAt:
                case Type::EditROI:
                case Type::Inspector:
                    m_data.emplace<MotionData>();
                    break;

                case Type::SetImage:
                    m_data.emplace<ImageData>();
                    break;

                case Type::SetImageTexture:
                case Type::SetImageSharedTexture:
                    m_data.emplace<TextureData>();
                    break;

                case Type::RegisterTexturePool:
                case Type::UnregisterTexturePool:
                    m_data.emplace<PoolData>();
                    break;

                case Type::SubmitTextureFrame:
                    m_data.emplace<FrameData>();
                    break;

                case Type::AddLayer:
                    m_data.emplace<std::unique_ptr<Layer>>();
                    break;

                case Type::AddROI:
                case Type::UpdateROI:
                case Type::RemoveROI:
                case Type::SetSelectedROI:
                case Type::QueryROI:
                case Type::SetROIEditMode:
                case Type::SetROIChangeCallback:
                    m_data.emplace<ROIData>();
                    break;

                case Type::Crosshair:
                case Type::MenuInput:
                    m_data.emplace<OverlayData>();
                    break;

                case Type::FitImage:
                case Type::ActualSize:
                case Type::StopAnimation:
                case Type::GetOriginalImage:
                case Type::ClearImage:
                case Type::ToggleImageVisible:
                case Type::ClearROIs:
                case Type::GetSelectedROI:
                    break;
                }
            }

            [[nodiscard]] Type GetType() const noexcept
            {
                return m_type;
            }

            ControlData& Control()
            {
                return std::get<ControlData>(m_data);
            }
            MotionData& Motion()
            {
                return std::get<MotionData>(m_data);
            }
            ImageData& Image()
            {
                return std::get<ImageData>(m_data);
            }
            TextureData& Texture()
            {
                return std::get<TextureData>(m_data);
            }
            PoolData& Pool()
            {
                return std::get<PoolData>(m_data);
            }
            FrameData& Frame()
            {
                return std::get<FrameData>(m_data);
            }
            std::unique_ptr<Layer>& OwnedLayer()
            {
                return std::get<std::unique_ptr<Layer>>(m_data);
            }
            ROIData& ROI()
            {
                return std::get<ROIData>(m_data);
            }
            OverlayData& Overlay()
            {
                return std::get<OverlayData>(m_data);
            }

            // 동기 완료 정보는 명령의 입력 데이터와 별개로 유지한다.
            std::shared_ptr<RenderCommandCompletion> m_completion;

        private:
            Type m_type;
            std::variant<
                std::monostate,
                ControlData,
                MotionData,
                ImageData,
                TextureData,
                PoolData,
                FrameData,
                std::unique_ptr<Layer>,
                ROIData,
                OverlayData>
                m_data;
        };

    private:
        // --- 호출 규칙 · 상태 검사 --- //
        HRESULT CheckThread() const noexcept;
        HRESULT CheckReady() const noexcept;
        void RecordError(HRESULT result) noexcept;
        bool TryHandleCommandError(const RenderCommand& command, HRESULT result) noexcept;
        void RecordRenderFailure(HRESULT result) noexcept;

        // --- 공유 풀 등록 · 프레임 접수 검사 --- //
        static HRESULT CreateTexturePoolRegistration(
            TextureHandleKind kind,
            std::span<const TexturePoolSlot> slots,
            FrameReturnedCallback onFrameReturned,
            std::unique_ptr<TexturePoolRegistration>& registration) noexcept;

        // 제출 스레드에서 m_commandMutex를 잡은 상태로 호출한다.
        HRESULT ValidateTextureFrameLocked(const SharedFrameId& frame) const noexcept;

        // --- 공유 프레임 반환 · 취소 (렌더 스레드) --- //
        // 일치하는 미반환 프레임을 찾아 슬롯을 비웠을 때만 true를 반환한다.
        [[nodiscard]] bool ReleaseTextureFrameSlot(const FrameReturnInfo& info) noexcept;

        // 실행하지 못한 프레임의 접근 권한을 반환하고 결과를 통지한다.
        void CancelTextureFrame(RenderCommand& command) noexcept;

        // 렌더 스레드에서 호출한다. 사용자 콜백은 내부 잠금 밖에서 실행한다.
        void CompleteTextureFrame(RenderCommand& command, const FrameReturnInfo& info) noexcept;

        // --- 명령 큐 · 동기 완료 --- //
        enum class MergeKey : std::size_t
        {
            Inspector,
            Crosshair,
            ROIHover,
            MenuHover,
            PanBy,
            Resize,
            None
        };

        HRESULT PostRenderCommand(RenderCommand command) noexcept;
        static MergeKey GetMergeKey(RenderCommand& command) noexcept;
        bool TryMergePendingCommandLocked(MergeKey key, RenderCommand& command) noexcept;
        void RecordMergeIndexLocked(MergeKey key) noexcept;
        static bool IsSupersededFrame(const SharedFrameId& frame, RenderCommand* next) noexcept;
        HRESULT EnqueueRenderCommandLocked(RenderCommand& command) noexcept;
        HRESULT SubmitSynchronousCommand(
            RenderCommand& command,
            std::shared_ptr<RenderCommandCompletion>& completion) noexcept;
        HRESULT PostRenderCommandAndWait(
            RenderCommand command,
            ROIId* selectedROIId = nullptr,
            SharedImage* original = nullptr) noexcept;
        HRESULT PostPoolCommandAndWait(RenderCommand command) noexcept;
        HRESULT PostROICommand(RenderCommand::Type type, const ROIInput& input) noexcept;
        void CompleteRenderCommand(RenderCommand& command, HRESULT result) noexcept;

        HRESULT PostImageCommand(
            DXGI_FORMAT format,
            UINT width,
            UINT height,
            UINT stride,
            std::span<const std::uint8_t> pixels) noexcept;

        HRESULT ProcessRenderCommands(std::stop_token stopToken, std::vector<RenderCommand>& commands) noexcept;

        // --- 스레드 --- //
        HRESULT StartRenderThread(HWND window);
        void RequestRenderStop() noexcept;
        void StopRenderThread() noexcept;

        void RenderThreadMain(
            std::stop_token stopToken,
            HWND window,
            HANDLE initializationCompleted,
            HRESULT& initializationResult) noexcept;

        // --- 입력 · 팬 상태 --- //
        void StopPan() noexcept;
        void CancelInteraction() noexcept;
        void UpdatePan(POINT current);

        // --- 이미지 파일 --- //
        static constexpr UINT FileCompleted = WM_APP + 0x146;
        static constexpr UINT_PTR FileTimer = 0x4946;
        HRESULT StartFile(ImageFileOperation operation, const wchar_t* path);
        HRESULT ShowFileDialog(ImageFileOperation operation);
        LRESULT FinishFile(UINT_PTR serial);
        void StopFile() noexcept;

        // --- 포인터 표시 · 컨텍스트 메뉴 --- //
        Point2D TrackPointer(POINT cursor) const noexcept;
        void UpdateInspector(Point2D point);
        void UpdateCrosshair(Point2D point);
        HRESULT PostCrosshair(Point2D point, D2D1_COLOR_F color);
        void OpenMenu(POINT point);
        void CloseMenu();
        void ActivateMenuItem();
        void ExecuteMenuCommand(UI::Command command, Point2D anchor);
        void PostMenu(UI::MenuAction action, int index = -1, Point2D point = {});
        static Point2D MenuPoint(LPARAM location) noexcept;
        void HandleMenuKey(WPARAM key);

        // --- 렌더 요청 --- //
        HRESULT QueueRender() noexcept;

        // --- 윈도우 수명 · 메시지 진입점 --- //
        void CleanupWindow() noexcept;
        void FinishWindowCleanup() noexcept;
        HRESULT ReleaseClass() noexcept;
        static bool ValidBounds(const RECT& bounds, bool allowEmpty) noexcept;
        LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
        static LRESULT CALLBACK WindowProc(
            HWND window,
            UINT message,
            WPARAM wParam,
            LPARAM lParam) noexcept;

        // --- 윈도우 메시지별 처리 --- //
        // 메시지별 처리는 WMHandler.cpp에 모은다.
        LRESULT OnPaint();
        LRESULT OnSize();
        LRESULT OnDpiChangedAfterParent();
        LRESULT OnWindowPosChanged(WPARAM wParam, LPARAM lParam);
        LRESULT OnEditMouse(EditAction action, LPARAM lParam);
        void ReleaseEditCapture() noexcept;
        LRESULT OnLButtonDown(LPARAM lParam, bool doubleClick = false);
        LRESULT OnLButtonUp(LPARAM lParam);
        LRESULT OnMButtonDown(WPARAM wParam, LPARAM lParam);
        LRESULT OnMouseLeave();
        LRESULT OnRButtonDown(LPARAM lParam);
        LRESULT OnMouseMove(WPARAM wParam, LPARAM lParam);
        LRESULT OnRButtonUp(LPARAM lParam);
        LRESULT OnCaptureChanged();
        LRESULT OnMouseWheel(WPARAM wParam, LPARAM lParam);
        LRESULT OnCancelMode(WPARAM wParam, LPARAM lParam);
        LRESULT OnKillFocus(WPARAM wParam, LPARAM lParam);
        LRESULT OnShowWindow(WPARAM wParam, LPARAM lParam);
        LRESULT OnKeyDown(WPARAM wParam, LPARAM lParam);
        LRESULT OnKeyUp(WPARAM wParam, LPARAM lParam);
        LRESULT OnTimer(WPARAM wParam, LPARAM lParam);
        LRESULT OnEraseBkgnd();
        LRESULT OnDestroy();

    private:
        // --- 렌더 엔진 --- //
        Engine m_engine;

        // --- 윈도우 · UI 호출 상태 --- //
        HWND m_window = nullptr;
        bool m_inputEnabled = true;
        HMODULE m_module = nullptr;
        ATOM m_classAtom = 0;
        wchar_t m_className[96]{};
        DWORD m_threadId = GetCurrentThreadId();
        HRESULT m_lastResult = S_OK;
        // UI 스레드 전용. 창 파괴 메시지가 중첩되어도 종료 요청은 한 번만 한다.
        enum class ViewState
        {
            Empty,
            Creating,
            Running,
            Closing,
            Closed
        };
        ViewState m_viewState = ViewState::Empty;
        bool m_lifecycleBusy = false; // 창 생성·파괴 및 동기 대기 중 API 재진입 차단

        // --- 이미지 파일 --- //
        struct FileOperation
        {
            ImageFileOperation m_type{};
            ImageData m_decoded;
            HRESULT m_result = E_PENDING;
            std::atomic<bool> m_completed = false;
            std::jthread m_thread;
        };

        // 파일 작업자와 공유하는 작업 데이터와 UI에서만 변경하는 상태를 분리한다.
        struct FileUIState
        {
            bool m_dialogOpen = false;
            UINT_PTR m_serial = 0;
            HRESULT m_lastResult = S_FALSE;
            ImageFileCallback m_callback = nullptr;
            void* m_userData = nullptr;
        };

        FileOperation m_file;
        FileUIState m_fileUI;

        // --- 창 단위 입력 상태 (UI 스레드) --- //
        struct PanInput
        {
            enum class State
            {
                Idle,
                Pressed,
                Dragging
            };

            State m_state = State::Idle;
            POINT m_lastPosition{};
            PanVelocity m_velocity;

            [[nodiscard]] bool IsActive() const noexcept
            {
                return m_state != State::Idle;
            }

            void Reset() noexcept
            {
                m_state = State::Idle;
                m_lastPosition = {};
                m_velocity.Reset();
            }
        };

        struct ROIInputState
        {
            ROIEditMode m_mode = ROIEditMode::Select;
            bool m_captured = false;
        };

        struct PointerOverlay
        {
            Point2D m_inspectorPoint{-1, -1};
            Point2D m_crosshairPoint{-1, -1};
            D2D1_COLOR_F m_crosshairColor{0.0f, 1.0f, 1.0f, 0.85f};
            bool m_crosshairEnabled = false;
        };

        struct MenuState
        {
            UI::MenuLayout m_layout;
            Point2D m_anchor{}; // 패널 위치가 보정되기 전의 우클릭 지점 (뷰 픽셀)
            bool m_enabled = true;
            ContextMenuCallback m_callback = nullptr;
            void* m_userData = nullptr;
            bool m_open = false;
            int m_hover = -1;
            int m_pressed = -1;

            // 열고 닫을 때 항목과 콜백은 유지하고 이번 조작에만 쓰는 값을 지운다.
            void SetOpen(bool open) noexcept
            {
                m_open = open;
                m_hover = -1;
                m_pressed = -1;
            }
        };

        PanInput m_pan;
        ROIInputState m_roiInput;
        PointerOverlay m_pointer;
        MenuState m_menu;

        // --- 창을 다시 만들어도 유지하는 설정 --- //
        struct ViewSettings
        {
            std::uint64_t m_decodeLimit = 4ull * 1024 * 1024 * 1024;
            std::optional<std::uint64_t> m_cpuLodBudget;
            bool m_zoomAnimationEnabled = true;
            bool m_panInertiaEnabled = true;
        };

        ViewSettings m_settings;

        // --- 명령 큐 · 공유 접수 상태의 잠금 --- //
        // 큐와 슬롯 접수·반환 기록을 짧게 보호한다.
        std::mutex m_commandMutex;
        std::vector<RenderCommand> m_renderCommands;
        // 0은 미등록, 나머지는 생산자 큐의 인덱스 + 1이다. 벡터 재할당에도 유효하다.
        std::array<std::size_t, static_cast<std::size_t>(MergeKey::None)> m_mergeIndices{};

        bool m_acceptingCommands = false;
        DWORD m_renderThreadId = 0; // 렌더 스레드의 동기 명령 재진입을 막는다.

        // --- 공유 풀 접수 상태 (m_commandMutex로 보호) --- //
        struct SlotState
        {
            std::uint64_t m_pendingSequence = 0;
            HRESULT m_error = S_OK;
        };

        struct TexturePoolState
        {
            std::vector<SlotState> m_slots;
            HRESULT m_syncError = S_OK;
            std::uint64_t m_lastSubmittedSequence = 0;
            std::uint64_t m_generation = 0;

            // 제출 명령에 복사한다. userData의 수명은 사용자가 관리한다.
            FrameReturnedCallback m_callback = nullptr;
            void* m_userData = nullptr;
        };

        TexturePoolState m_pool;
        // 등록·해제 중인 호출과 마지막 발급 번호는 활성 풀을 초기화해도 유지한다.
        bool m_poolChanging = false;
        std::uint64_t m_lastPoolGeneration = 0;

        // --- 스레드 · 작업 알림 · 비동기 오류 --- //
        // 렌더 스레드 시작 전 등록하고 join 이후에만 해제한다.
        RenderErrorCallback m_renderErrorCallback = nullptr;
        void* m_renderErrorUserData = nullptr;

        std::atomic<bool> m_renderActive{false};
        std::atomic<HRESULT> m_asyncResult{S_OK};
        std::atomic<HRESULT> m_lastCommandError{S_OK};
        // 대기 상태는 렌더 스레드 전용이며 누적 횟수만 외부에서 조회한다.
        bool m_hasPendingVideoFrame = false;
        std::atomic<std::uint64_t> m_presentedFrameCount{0};
        HANDLE m_renderWakeEvent = nullptr; // 새 작업과 종료 요청을 알린다.
        // 참조하는 멤버보다 뒤에 선언한다. 정상 종료는 StopRenderThread에서 명시적으로 기다린다.
        std::jthread m_renderThread;
    };
}
