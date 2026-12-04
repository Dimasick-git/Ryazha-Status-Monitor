class MainMenu;

class ResolutionsOverlay : public tsl::Gui {
private:
    char Resolutions_c[512] = {0};
    char Resolutions2_c[512] = {0};
    ResolutionSettings settings;
    bool skipOnce = true;
    bool runOnce = true;
    u64 lastDataUpdateTick = 0;

    // Repositioning variables (matching Mini)
    int frameOffsetX = 0;
    int frameOffsetY = 0;
    bool isDragging = false;
    size_t framePadding = 10;
    static constexpr int screenWidth = 1280;
    static constexpr int screenHeight = 720;

    bool originalUseRightAlignment = ult::useRightAlignment;

    struct ButtonState {
        std::atomic<bool> plusDragActive{false};
        std::atomic<bool> touchDragActive{false};
    } buttonState;

    Thread touchPollThread;
    bool touchPollStarted = false;          // поток опроса создан и запущен
    hudtouch::InputPoll touchFallback;      // не создался — опрос из handleInput
    std::atomic<bool> touchPollRunning{false};

    std::atomic<bool> inputDetected{false};

    void updateLayerPos() {
        if (!ult::limitedMemory) return;
        const int pos = std::max(std::min(
            (int)(frameOffsetX * 1.5f + 0.5f) - tsl::impl::currentUnderscanPixels.first,
            1280 - 32 - tsl::impl::currentUnderscanPixels.first), 0);
        tsl::gfx::Renderer::get().setLayerPos(pos, 0);
        ult::layerEdge = frameOffsetX;  // touch-space (1280px), NOT VI-space (pos)
    }
public:
    ResolutionsOverlay() {
        tsl::hlp::requestForeground(false);
        disableJumpTo = true;
        GetConfigSettings(&settings);
        
        // Load saved frame offsets
        frameOffsetX = hudStartX(settings.frameOffsetX, "game_resolutions");   // справа — своё место
        frameOffsetY = settings.frameOffsetY;
        framePadding = settings.framePadding;
        
        updateLayerPos();

        if (settings.disableScreenshots) {
            tsl::gfx::Renderer::get().removeScreenshotStacks();
        }
        deactivateOriginalFooter = true;
        FullMode = false;
        TeslaFPS = settings.refreshRate;
        StartFPSCounterThread();

        // Start touch polling thread for instant response at low FPS
        touchPollRunning.store(true, std::memory_order_release);
        lazythread::start(&touchPollThread, [](void* arg) -> void {
            ResolutionsOverlay* overlay = static_cast<ResolutionsOverlay*>(arg);
            
            // Allow only Player 1 and handheld mode
            const HidNpadIdType id_list[2] = { HidNpadIdType_No1, HidNpadIdType_Handheld };
            
            // Configure HID system to only listen to these IDs
            hidSetSupportedNpadIdType(id_list, 2);
            
            // Configure input for up to 2 supported controllers (P1 + Handheld)
            padConfigureInput(2, HidNpadStyleSet_NpadStandard | HidNpadStyleTag_NpadSystemExt);
            
            // Initialize separate pad states for both controllers
            PadState pad_p1;
            PadState pad_handheld;
            padInitialize(&pad_p1, HidNpadIdType_No1);
            padInitialize(&pad_handheld, HidNpadIdType_Handheld);
            
            u64 plusHoldStart = 0;
            u64 touchHoldStart = 0;
            // Touch must ORIGINATE inside the overlay bounds to arm repositioning.
            // wasTouching tracks finger-down state across polls so we can detect the
            // press edge; touchSequenceValid latches whether that press landed in bounds.
            // A finger that starts elsewhere and slides onto the overlay stays invalid
            // for the whole contact, so it can never trigger an accidental move.
            bool wasTouching = false;
            bool touchSequenceValid = false;
            const u64 TOUCH_HOLD_THRESHOLD_NS = (u64)overlay->settings.touchMoveDelayMs * 1'000'000ULL;
            const u64 PLUS_HOLD_THRESHOLD_NS  = (u64)overlay->settings.buttonMoveDelayMs * 1'000'000ULL;
        
            HidTouchScreenState state = {0};
            
        
            while (overlay->touchPollRunning.load(std::memory_order_acquire)) {
                // Sleep gate: touch panel is off during sleep — block until wake.
                if (tsl::hlp::waitWhileSleeping()) continue;

                // Only poll when rendering and not dragging
                {
                    overlay->inputDetected.store(false, std::memory_order_release);
                    const u64 now = armTicksToNs(armGetSystemTick());
                    
                    // Check touch in bounds
                    if (hidGetTouchScreenStates(&state, 1) && state.count > 0) {
                        const int touchX = state.touches[0].x;
                        const int touchY = state.touches[0].y;
                        
                        // Палец лёг на HUD (рамка последнего кадра, не окно оверлея или панель sys-quick на этом месте) —
                        // решается в миг касания, дальше до отпускания как решено: слой едет за пальцем, рамка отстаёт.
                        const bool inBounds = wasTouching ? touchSequenceValid : hudtouch::pressOnHud(touchX, touchY);
                        
                        // Latch validity on the press edge only. If the finger went down
                        // outside the overlay, this contact can never arm repositioning,
                        // even if it is later dragged over the overlay.
                        if (!wasTouching) touchSequenceValid = inBounds;
                        wasTouching = true;
                        
                        if (inBounds && touchSequenceValid) {
                            if (overlay->buttonState.touchDragActive.load(std::memory_order_acquire)) {
                                // Drag already confirmed — keep input signalled
                                overlay->inputDetected.store(true, std::memory_order_release);
                            } else {
                                if (touchHoldStart == 0) touchHoldStart = now;
                                if (now - touchHoldStart >= TOUCH_HOLD_THRESHOLD_NS) {
                                    overlay->inputDetected.store(true, std::memory_order_release);
                                    overlay->buttonState.touchDragActive.exchange(true, std::memory_order_acq_rel);
                                }
                            }
                        } else {
                            // Touch out of overlay bounds — reset hold timer
                            touchHoldStart = 0;
                            overlay->buttonState.touchDragActive.exchange(false, std::memory_order_acq_rel);
                        }
                    } else {
                        // No touch detected — finger lifted. Reset hold timer, the
                        // drag-ready flag, and the origin latch for the next contact.
                        touchHoldStart = 0;
                        wasTouching = false;
                        touchSequenceValid = false;
                        hudtouch::release();
                        overlay->buttonState.touchDragActive.exchange(false, std::memory_order_acq_rel);
                    }
                    
                    // Poll buttons from both controllers
                    padUpdate(&pad_p1);
                    padUpdate(&pad_handheld);
                    
                    // Combine input from both controllers
                    const u64 keysHeld = padGetButtons(&pad_p1) | padGetButtons(&pad_handheld);
                    
                    
                    // Track PLUS hold duration
                    if ((keysHeld & KEY_PLUS) && !(keysHeld & ~KEY_PLUS & ALL_KEYS_MASK)) {
                        if (plusHoldStart == 0) {
                            plusHoldStart = now;
                        }
                        if (now - plusHoldStart >= PLUS_HOLD_THRESHOLD_NS) {
                            // Long enough to start drag
                            overlay->inputDetected.store(true, std::memory_order_release);
                            overlay->buttonState.plusDragActive.exchange(true, std::memory_order_acq_rel);
                        }
                    }

                    else {
                        plusHoldStart = 0;
                        overlay->buttonState.plusDragActive.exchange(false, std::memory_order_acq_rel);
                    }
                    
                    // Disable rendering on any input, re-enable when no input
                    static bool resetOnce = true;
                    if (overlay->inputDetected.load(std::memory_order_acquire)) {
                        if (resetOnce && isRendering) {
                            isRendering = false;
                            leventSignal(&renderingStopEvent);
                            resetOnce = false;
                        }
                    } else {
                        resetOnce = true;
                    }
                }

                if (ult::limitedMemory) {
                    static auto lastUnderscanPixels = std::make_pair(0, 0);

                    if (lastUnderscanPixels != tsl::impl::currentUnderscanPixels) {
                        for (int i = 0; i < 2; i++) {
                            tsl::gfx::Renderer::get().updateLayerSize();
                            overlay->updateLayerPos();
                        }
                    }
                    lastUnderscanPixels = tsl::impl::currentUnderscanPixels;
                }
                
                svcSleepThread(16000000ULL*2); // 16ms polling
            }
        }, this, 0x1000, 0x2B, -2, "resolutions input poll", &touchPollStarted, true);
    }

    ~ResolutionsOverlay() {
        // Stop touch polling thread
        touchPollRunning.store(false, std::memory_order_release);
        lazythread::stop(&touchPollThread);   // не пошёл — снимается из очереди

        EndFPSCounterThread();
        TeslaFPS = 60;
        if (settings.disableScreenshots) {
            tsl::gfx::Renderer::get().addScreenshotStacks();
        }
        deactivateOriginalFooter = false;
        ult::useRightAlignment = originalUseRightAlignment;
        fixForeground = true;
        FullMode = true;

        if (ult::limitedMemory)
            ult::layerEdge = (ult::useRightAlignment && ult::correctFrameSize) ? (1280 - 448) : 0;
    }

    resolutionCalls m_resolutionRenderCalls[8] = {0};
    resolutionCalls m_resolutionViewportCalls[8] = {0};
    bool gameStart = false;
    uint8_t resolutionLookup = 0;
    u64 lastGameSeenTick = 0;
    bool waitingForGame = true;

    virtual tsl::elm::Element* createUI() override {

        auto* Status = new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer *renderer, u16 x, u16 y, u16 w, u16 h) {
            int base_y = 0;
            int base_x = 0;
            int clippingOffsetX = 0, clippingOffsetY = 0;
        
            const float uiScale = std::clamp(settings.touchScalePercent / 100.0f, 0.70f, 1.50f);
            int total_width = std::clamp<int>(std::lround((360 - 20) * uiScale), 238, 510);
            int total_height = std::clamp<int>(std::lround(200 * uiScale), 140, 300);

            // Space width at fixed reference size — used for both borderThicknessPx and
            // cornerRadius below, so we compute it once here before bExpand.
            const float _crSpW = (float)renderer->getTextDimensions(" ", false, 16).first;
            const float _crSpace = (_crSpW > 0.5f) ? _crSpW : 4.0f;
            const int borderThicknessPx = std::max(1, (int)(_crSpace * (float)settings.borderThickness / 10.0f * uiScale + 0.5f));

            // Expand the rounded rect by borderThicknessPx on each side when the
            // border is on, so the border stroke never overlaps interior content.
            // Mirrors the Mini fix: right side += borderThicknessPx,
            // top + bottom += borderThicknessPx each.
            const int bExpand = settings.useBorder ? borderThicknessPx : 0;
            total_width  += bExpand;
            total_height += 2 * bExpand;
            
            int _frameOffsetX;
            
            // In limited memory mode, correct frameOffsetX first, then calculate _frameOffsetX
            if (ult::limitedMemory) {
                // Calculate valid range for frameOffsetX (in full 1280px coordinate space)
                const int minFrameX = framePadding - base_x;
                const int maxFrameX = screenWidth - framePadding - total_width - base_x;
                
                // Clamp frameOffsetX to valid bounds
                if (frameOffsetX < minFrameX) {
                    frameOffsetX = minFrameX;
                } else if (frameOffsetX > maxFrameX) {
                    frameOffsetX = maxFrameX;
                }
                
                // Check Y bounds
                const int minFrameY = framePadding - base_y;
                const int maxFrameY = screenHeight - framePadding - total_height - base_y;
                
                if (frameOffsetY < minFrameY) {
                    frameOffsetY = minFrameY;
                } else if (frameOffsetY > maxFrameY) {
                    frameOffsetY = maxFrameY;
                }
                
                // Now calculate _frameOffsetX for the 448px layer
                _frameOffsetX = std::max(0, frameOffsetX - (1280-448));
                
                // Update layer position
                updateLayerPos();
            } else {
                // Non-limited memory mode - use original clipping offset logic
                _frameOffsetX = frameOffsetX;
                
                // Check clipping bounds
                if (base_x + _frameOffsetX < int(framePadding))
                    clippingOffsetX = framePadding - (base_x + _frameOffsetX);
                else if ((base_x + _frameOffsetX + total_width) > static_cast<int>(screenWidth - framePadding))
                    clippingOffsetX = (screenWidth - framePadding) - (base_x + _frameOffsetX + total_width);
            
                if (base_y + frameOffsetY < int(framePadding))
                    clippingOffsetY = framePadding - (base_y + frameOffsetY);
                else if ((base_y + frameOffsetY + total_height) > static_cast<int>(screenHeight - framePadding))
                    clippingOffsetY = (screenHeight - framePadding) - (base_y + frameOffsetY + total_height);
            }

            const int final_base_x = base_x + _frameOffsetX + clippingOffsetX;
            const int final_base_y = base_y + frameOffsetY + clippingOffsetY;
        
            const tsl::Color bgColor = !isDragging ? settings.backgroundColor : settings.focusBackgroundColor;
        
            const u64 curTick = armGetSystemTick();

            // guard: ensure lastGameSeenTick is initialized to something reasonable
            if (lastGameSeenTick == 0) lastGameSeenTick = curTick;

            // threshold in ns (100 ms)
            static constexpr u64 CHECK_NS = 2000000000ULL;
        
            // Configurable Switch 2 frame border; offset 0 when border is off.
            const int borderOffset = settings.useBorder ? 1 : 0;
            // Corner radius in sp (tenths of a space) -> px. _crSpace is already
            // computed above (reused from the borderThicknessPx calculation).
            const int cornerRadius = (int)(_crSpace * (float)settings.cornerRadiusSp / 10.0f * uiScale + 0.5f);
            // Где HUD на экране — для касаний (hudtouch).
            hudtouch::publish(final_base_x, final_base_y, total_width, total_height);
            // Game detected
            if (gameStart && NxFps && NxFps->API >= 1 && (Resolutions_c[0] != '\0' && Resolutions2_c[0] != '\0')) {
                lastGameSeenTick = curTick;
                waitingForGame = true; // reset waiting state so next missing cycle shows "Checking..."
                renderer->drawRoundedRectSingleThreaded(final_base_x + borderOffset, final_base_y + borderOffset, total_width - (2*borderOffset), total_height - (2*borderOffset), cornerRadius, aWithOpacity(monitorGlassBackground(bgColor)));
        
                const int xOffset = std::lround(10.0f * uiScale);
                const int yOffset = std::lround(10.0f * uiScale) + bExpand;
                const int titleFont = std::clamp<int>(std::lround(20.0f * uiScale), 14, 30);
                const int valueFont = std::clamp<int>(std::lround(18.0f * uiScale), 12, 27);
                const int leftX = xOffset + final_base_x + std::lround(20.0f * uiScale);
                const int rightX = xOffset + final_base_x + total_width / 2 + std::lround(10.0f * uiScale);
                const int titleY = yOffset + final_base_y + std::lround(20.0f * uiScale);
                const int valueY = yOffset + final_base_y + std::lround(55.0f * uiScale);
                renderer->drawString("Depth", false, leftX, titleY, titleFont, settings.catColor);
                renderer->drawString(Resolutions_c, false, leftX, valueY, valueFont, settings.textColor);
                renderer->drawString("Viewport", false, rightX, titleY, titleFont, settings.catColor);
                renderer->drawString(Resolutions2_c, false, rightX, valueY, valueFont, settings.textColor);
            }
            // Game not detected
            else {
                renderer->drawRoundedRectSingleThreaded(final_base_x + borderOffset, final_base_y + borderOffset, total_width - (2*borderOffset), total_height - (2*borderOffset), cornerRadius, aWithOpacity(monitorGlassBackground(bgColor)));
        
                // Check elapsed time since last game detection
                u64 elapsed_ns = armTicksToNs(curTick - lastGameSeenTick);
                const bool under100ms = (elapsed_ns < CHECK_NS); // 100ms
        
                std::string msg;
                if (under100ms && waitingForGame)
                    msg = "Checking for game...";
                else {
                    msg = "Game is not running\nor it's incompatible.";
                    waitingForGame = false;
                }
        
                const int msgFont = std::clamp<int>(std::lround(20.0f * uiScale), 14, 30);
                const auto [textWidth, textHeight] = renderer->getTextDimensions(msg, false, msgFont);
                const int text_x = final_base_x + (total_width - textWidth) / 2;
                const int text_y = final_base_y + (total_height) / 2;
                
                renderer->drawString(msg, false, text_x, (under100ms && waitingForGame) ? text_y+textHeight/2 : text_y, msgFont, (under100ms && waitingForGame) ? 0xFFFF : 0xF00F);
            }

            if (settings.useBorder) {
                const auto w2 = makeBorderWheel(settings);
                renderer->drawBorderedRoundedRect(final_base_x, final_base_y, total_width, total_height,
                    borderThicknessPx, cornerRadius,
                    aWithOpacity(settings.borderColor),
                    settings.useDynamicBorder ? &w2 : nullptr);
            }
        });
        
        tsl::elm::HeaderOverlayFrame* rootFrame = new tsl::elm::HeaderOverlayFrame("", "");
        rootFrame->setContent(Status);

        return rootFrame;
    }

    virtual void update() override {

        const u64 _nowTick = armGetSystemTick();
        const bool shouldUpdateData = (_nowTick - lastDataUpdateTick) >= (systemtickfrequency / settings.sampleRate);
        if (shouldUpdateData) lastDataUpdateTick = _nowTick;

        if (shouldUpdateData && gameStart && NxFps) {
            if (!resolutionLookup) {
                NxFps -> renderCalls[0].calls = 0xFFFF;
                resolutionLookup = 1;
                return; // wait for game to overwrite sentinel before displaying
            }
            else if (resolutionLookup == 1) {
                if ((NxFps -> renderCalls[0].calls) != 0xFFFF) resolutionLookup = 2;
                else return;
            }
            memcpy(&m_resolutionRenderCalls, &(NxFps -> renderCalls), sizeof(m_resolutionRenderCalls));
            memcpy(&m_resolutionViewportCalls, &(NxFps -> viewportCalls), sizeof(m_resolutionViewportCalls));
            qsort(m_resolutionRenderCalls, 8, sizeof(resolutionCalls), compare);
            qsort(m_resolutionViewportCalls, 8, sizeof(resolutionCalls), compare);
            snprintf(Resolutions_c, sizeof Resolutions_c,
                "%dx%d, %d\n"
                "%dx%d, %d\n"
                "%dx%d, %d\n"
                "%dx%d, %d\n"
                "%dx%d, %d\n"
                "%dx%d, %d\n"
                "%dx%d, %d\n"
                "%dx%d, %d",
                m_resolutionRenderCalls[0].width, m_resolutionRenderCalls[0].height, m_resolutionRenderCalls[0].calls,
                m_resolutionRenderCalls[1].width, m_resolutionRenderCalls[1].height, m_resolutionRenderCalls[1].calls,
                m_resolutionRenderCalls[2].width, m_resolutionRenderCalls[2].height, m_resolutionRenderCalls[2].calls,
                m_resolutionRenderCalls[3].width, m_resolutionRenderCalls[3].height, m_resolutionRenderCalls[3].calls,
                m_resolutionRenderCalls[4].width, m_resolutionRenderCalls[4].height, m_resolutionRenderCalls[4].calls,
                m_resolutionRenderCalls[5].width, m_resolutionRenderCalls[5].height, m_resolutionRenderCalls[5].calls,
                m_resolutionRenderCalls[6].width, m_resolutionRenderCalls[6].height, m_resolutionRenderCalls[6].calls,
                m_resolutionRenderCalls[7].width, m_resolutionRenderCalls[7].height, m_resolutionRenderCalls[7].calls
            );
            snprintf(Resolutions2_c, sizeof Resolutions2_c,
                "%dx%d, %d\n"
                "%dx%d, %d\n"
                "%dx%d, %d\n"
                "%dx%d, %d\n"
                "%dx%d, %d\n"
                "%dx%d, %d\n"
                "%dx%d, %d\n"
                "%dx%d, %d",
                m_resolutionViewportCalls[0].width, m_resolutionViewportCalls[0].height, m_resolutionViewportCalls[0].calls,
                m_resolutionViewportCalls[1].width, m_resolutionViewportCalls[1].height, m_resolutionViewportCalls[1].calls,
                m_resolutionViewportCalls[2].width, m_resolutionViewportCalls[2].height, m_resolutionViewportCalls[2].calls,
                m_resolutionViewportCalls[3].width, m_resolutionViewportCalls[3].height, m_resolutionViewportCalls[3].calls,
                m_resolutionViewportCalls[4].width, m_resolutionViewportCalls[4].height, m_resolutionViewportCalls[4].calls,
                m_resolutionViewportCalls[5].width, m_resolutionViewportCalls[5].height, m_resolutionViewportCalls[5].calls,
                m_resolutionViewportCalls[6].width, m_resolutionViewportCalls[6].height, m_resolutionViewportCalls[6].calls,
                m_resolutionViewportCalls[7].width, m_resolutionViewportCalls[7].height, m_resolutionViewportCalls[7].calls
            );
        }
        if (FPSavg < 254) {
            gameStart = true;
        }
        else {
            gameStart = false;
            resolutionLookup = false;
        }
    
        if (!skipOnce) {
            if (runOnce) {
                if (!(tsl::notification && tsl::notification->isActive())) {
                    isRendering = true;
                    leventClear(&renderingStopEvent);
                } else {
                    wasRendering = true;
                }
                runOnce = false;
            }
        } else {
            skipOnce = false;
        }
    }

    virtual bool handleInput(u64 keysDown, u64 keysHeld, const HidTouchState &touchPos, HidAnalogStickState joyStickPosLeft, HidAnalogStickState joyStickPosRight) override {
        // Потоки режима, что не создались сразу (нет памяти), запускаются отсюда, когда она есть; поток опроса — только с
        // чистого листа, без касания и удержания Plus в опросе из цикла кадров.
        lazythread::poll(touchPollStarted || touchFallback.idle());
        // Поток опроса не создался — тот же опрос отсюда, каждый кадр (иначе HUD не берёт ни касание, ни Plus).
        if (!touchPollStarted) {
            const u64 fallbackKeys = touchFallback.step(buttonState, (u64)settings.touchMoveDelayMs * 1'000'000ULL,
                                                        (u64)settings.buttonMoveDelayMs * 1'000'000ULL);
            (void)fallbackKeys;
        }
        // Static variables to maintain drag state between function calls
        static bool oldTouchDetected = false;
        static bool oldPlusHeld = false;
        static HidTouchState initialTouchPos = {0};
        static int initialFrameOffsetX = 0;
        static int initialFrameOffsetY = 0;
        static constexpr int TOUCH_THRESHOLD = 8;
        static bool hasMoved = false;
    
        // Read the physical touchscreen directly. Framework coordinates can be
        // stale while a status-monitor VI layer is repositioned.
        HidTouchScreenState rawTouchState = {};
        const bool currentTouchDetected = hidGetTouchScreenStates(&rawTouchState, 1) > 0 && rawTouchState.count > 0;
        const HidTouchState& activeTouchPos = currentTouchDetected ? rawTouchState.touches[0] : touchPos;

        // Two fingers resize the complete resolution card and persist the scale.
        static bool pinchActive = false;
        static uint8_t pinchStartPercent = 100;
        static float pinchStartDistance = 0.0f;
        // Щипок — только у касания, начатого на HUD (не в меню рядом).
        const bool pinchDetected = currentTouchDetected && rawTouchState.count >= 2 &&
                                   hudtouch::owned.load(std::memory_order_acquire);
        if (pinchDetected) {
            const float dx = static_cast<float>(rawTouchState.touches[1].x) - static_cast<float>(rawTouchState.touches[0].x);
            const float dy = static_cast<float>(rawTouchState.touches[1].y) - static_cast<float>(rawTouchState.touches[0].y);
            const float distance = std::sqrt(dx * dx + dy * dy);
            if (!pinchActive || pinchStartDistance < 1.0f) {
                pinchActive = true;
                pinchStartDistance = std::max(distance, 1.0f);
                pinchStartPercent = settings.touchScalePercent;
            } else {
                const float gestureScale = std::clamp(distance / pinchStartDistance, 0.70f, 1.30f);
                settings.touchScalePercent = (uint8_t)std::clamp<int>(std::lround(pinchStartPercent * gestureScale), 70, 150);
            }
            buttonState.touchDragActive.store(false, std::memory_order_release);
        } else if (pinchActive) {
            ult::setIniFileValue(configIniPath, "game_resolutions", "touch_scale", std::to_string(settings.touchScalePercent));
            pinchActive = false;
        }
        
        static bool clearOnRelease = false;

        if (clearOnRelease && !isRendering) {
            clearOnRelease = false;
            if (!(tsl::notification && tsl::notification->isActive())) {
                isRendering = true;
                leventClear(&renderingStopEvent);
            } else {
                wasRendering = true; // hand off — notification completion path re-enables when done
            }
        }
        
        // Calculate overlay bounds
        // Cache bounds calculation
        static int cachedBaseX = 0;
        static int cachedBaseY = 0;
        static bool boundsNeedUpdate = true;
        
        // Only recalculate bounds when needed
        if (boundsNeedUpdate) {
            cachedBaseX = 0;
            cachedBaseY = 0;
            boundsNeedUpdate = false;
        }
        
        // Overlay dimensions based on game state
        int overlayWidth, overlayHeight;
        overlayWidth = 360-20;
        overlayHeight = 200;
        // Expand to match draw path when border is on
        if (settings.useBorder) {
            // Fixed reference space width (4.0px at size 16), same fallback as _crSpace floor.
            const float spaceRef = 4.0f;
            const int btPx = std::max(1, (int)(spaceRef * (float)settings.borderThickness / 10.0f + 0.5f));
            overlayWidth  += btPx;
            overlayHeight += 2 * btPx;
        }
        
        // Screen boundaries for clamping
        const int minX = -cachedBaseX + framePadding;
        const int maxX = screenWidth - overlayWidth - cachedBaseX - framePadding;
        const int minY = -cachedBaseY + framePadding;
        const int maxY = screenHeight - overlayHeight - cachedBaseY - framePadding;

        const bool plusDragReady = buttonState.plusDragActive.load(std::memory_order_acquire);

        // Check button states
        const bool currentPlusHeld = (keysHeld & KEY_PLUS) && !(keysHeld & ~KEY_PLUS & ALL_KEYS_MASK) && plusDragReady;
    
        // Handle touch dragging — activation timed by poll thread (500ms hold)
        const bool touchDragReady = buttonState.touchDragActive.load(std::memory_order_acquire);
        static bool oldTouchDragReady = false;
        
        if (!pinchDetected && currentTouchDetected && !isDragging && touchDragReady && !oldTouchDragReady) {
            // Poll thread confirmed 500ms in-bounds hold — start drag now
            isDragging = true;
            triggerOnFeedback();
            hasMoved = false;
            initialTouchPos = activeTouchPos;
            // Место за краем (справа без своего места — x = 1280, у края HUD держит только отрисовка) — сначала к краю:
            // иначе палец «выбирал» запас за краем, и HUD не двигался (03.12: «режим вообще не реагирует на касание»).
            frameOffsetX = std::max(minX, std::min(maxX, frameOffsetX));
            frameOffsetY = std::max(minY, std::min(maxY, frameOffsetY));
            initialFrameOffsetX = frameOffsetX;
            initialFrameOffsetY = frameOffsetY;
        } else if (!pinchDetected && currentTouchDetected && isDragging && !currentPlusHeld) {
            // Continue touch dragging
            const int touchX = activeTouchPos.x;
            const int touchY = activeTouchPos.y;
            const int deltaX = touchX - initialTouchPos.x;
            const int deltaY = touchY - initialTouchPos.y;
            
            // Check if we've moved enough to consider this a drag
            if (!hasMoved) {
                const int totalMovement = abs(deltaX) + abs(deltaY);
                if (totalMovement >= TOUCH_THRESHOLD) {
                    hasMoved = true;
                }
            }
            
            if (hasMoved) {
                // Update frame offsets with boundary checking
                const int newFrameOffsetX = std::max(minX, std::min(maxX, initialFrameOffsetX + deltaX));
                const int newFrameOffsetY = std::max(minY, std::min(maxY, initialFrameOffsetY + deltaY));
                
                frameOffsetX = newFrameOffsetX;
                frameOffsetY = newFrameOffsetY;

                updateLayerPos();

                boundsNeedUpdate = true;
            }
        } else if (!pinchDetected && !currentTouchDetected && oldTouchDetected && isDragging && !currentPlusHeld) {
            // Touch just released
            if (hasMoved) {
                // Save position when touch drag ends
                auto iniData = ult::getParsedDataFromIniFile(configIniPath);
                iniData["game_resolutions"][hudXKey()] = std::to_string(frameOffsetX);
                iniData["game_resolutions"]["frame_offset_y"] = std::to_string(frameOffsetY);
                ult::saveIniFileData(configIniPath, iniData);
            }
            
            // Reset touch drag state
            isDragging = false;
            hasMoved = false;
            clearOnRelease = true;
            triggerOffFeedback(true);
        }
        oldTouchDragReady = touchDragReady && currentTouchDetected;
    
        // Handle joystick dragging (MINUS + right joystick OR PLUS + left joystick)
        if (currentPlusHeld && !isDragging) {
            // Start joystick dragging
            isDragging = true;
            triggerOnFeedback();
        } else if (currentPlusHeld && isDragging) {
            // Continue joystick dragging
            static constexpr int JOYSTICK_DEADZONE = 20;
            
            // Choose the appropriate joystick based on which button is held
            // Accept EITHER stick while PLUS is held: use whichever is deflected
            // further from center, so PLUS + left stick and PLUS + right stick both
            // reposition the overlay identically.
            const long leftMag2  = (long)joyStickPosLeft.x  * (long)joyStickPosLeft.x  +
                                   (long)joyStickPosLeft.y  * (long)joyStickPosLeft.y;
            const long rightMag2 = (long)joyStickPosRight.x * (long)joyStickPosRight.x +
                                   (long)joyStickPosRight.y * (long)joyStickPosRight.y;
            const HidAnalogStickState& activeJoystick =
                (rightMag2 > leftMag2) ? joyStickPosRight : joyStickPosLeft;
            
            // Only move if joystick is outside deadzone
            if (abs(activeJoystick.x) > JOYSTICK_DEADZONE || abs(activeJoystick.y) > JOYSTICK_DEADZONE) {
                // Calculate joystick magnitude
                const float magnitude = sqrt((float)(activeJoystick.x * activeJoystick.x + activeJoystick.y * activeJoystick.y));
                const float normalizedMagnitude = magnitude / 32767.0f;
                
                // Smooth curve for sensitivity
                static constexpr float baseSensitivity = 0.00008f;
                static constexpr float maxSensitivity = 0.0005f;
                
                const float curveValue = pow(normalizedMagnitude, 8.0f);
                const float currentSensitivity = baseSensitivity + (maxSensitivity - baseSensitivity) * curveValue;
                
                // Calculate movement delta with fractional accumulation
                static float accumulatedX = 0.0f;
                static float accumulatedY = 0.0f;
                
                accumulatedX += (float)activeJoystick.x * currentSensitivity;
                accumulatedY += -(float)activeJoystick.y * currentSensitivity;
                
                const int deltaX = (int)accumulatedX;
                const int deltaY = (int)accumulatedY;
                accumulatedX -= deltaX;
                accumulatedY -= deltaY;
                
                // Update frame offsets with boundary checking
                const int newFrameOffsetX = std::max(minX, std::min(maxX, frameOffsetX + deltaX));
                const int newFrameOffsetY = std::max(minY, std::min(maxY, frameOffsetY + deltaY));
                
                frameOffsetX = newFrameOffsetX;
                frameOffsetY = newFrameOffsetY;

                updateLayerPos();

                boundsNeedUpdate = true;
            }
        } else if ((!currentPlusHeld && oldPlusHeld) && isDragging) {
            // Button just released - stop joystick dragging
            auto iniData = ult::getParsedDataFromIniFile(configIniPath);
            iniData["game_resolutions"][hudXKey()] = std::to_string(frameOffsetX);
            iniData["game_resolutions"]["frame_offset_y"] = std::to_string(frameOffsetY);
            ult::saveIniFileData(configIniPath, iniData);
            isDragging = false;
            clearOnRelease = true;
            triggerOffFeedback(true);
        }
        
        // Update state for next frame
        oldTouchDetected = currentTouchDetected;
        oldPlusHeld = currentPlusHeld;
        
        // Handle existing key input logic (but don't interfere with dragging)
        if (!isDragging) {
            if (isKeyComboPressed(keysHeld, keysDown)) {
                isRendering = false;
                leventSignal(&renderingStopEvent);
                runOnce = true;
                skipOnce = true;
                TeslaFPS = 60;
                lastSelectedItem = "Game Resolutions";
                lastMode = "";
                if (skipMain) {
                    lastMode = "return";
                    tsl::goBack();
                }
                else {
                    tsl::setNextOverlay(filepath.c_str(), "--lastSelectedItem 'Game Resolutions'");
                    tsl::Overlay::get()->close();
                }
                return true;
            }
        }
        
        // Return true if we handled the input (during dragging)
        return isDragging;
    }
};
