#include <inttypes.h>
#include <string.h>

#include "misc.h"

#include "constants.h"
#include "endian.h"
#include "iap.h"
#include "macros.h"
#include "pack-util.h"
#include "platform.h"
#include "span.h"
#include "spec/iap.h"
#include "spec/lingoes/general/set-internal-battery-charging-state.h"
#include "spec/lingoes/sound-check-state.h"
#include "unaligned.h"

enum TransIDSupport {
    TransIDUnknown,
    TransIDSupported,
    TransIDNotSupported,
};

static struct IAPContextButtons parse_context_button_bits(uint8_t bits[4], struct IAPContextButtons* current) {
    struct IAPContextButtons new;
    struct IAPContextButtons released;

#define process(field, Mask, bits)                                    \
    new.field      = !!(bits & IAPContextButtonStatusButtons_##Mask); \
    released.field = current->field && !new.field;

    process(play_pause, PlayPause, bits[0]);
    process(volume_up, VolumeUp, bits[0]);
    process(volume_down, VolumeDown, bits[0]);
    process(next_track, NextTrack, bits[0]);
    process(prev_track, PrevTrack, bits[0]);
    process(next_album, NextAlbum, bits[0]);
    process(prev_album, PrevAlbum, bits[0]);
    process(stop, Stop, bits[0]);
    process(play, PlayResume, bits[1]);
    process(pause, Pause, bits[1]);
    process(mute_toggle, MuteToggle, bits[1]);
    process(next_chapter, NextChapter, bits[1]);
    process(prev_chapter, PrevChapter, bits[1]);
    process(next_playlist, NextPlaylist, bits[1]);
    process(prev_playlist, PrevPlaylist, bits[1]);
    process(shuffle_advance, ShuffleSettingAdvance, bits[1]);
    process(repeat_advance, RepeatSettingAdvance, bits[2]);

#undef process

    *current = new;
    return released;
}

IAPBool iap_init_ctx(struct IAPContext* ctx, struct IAPOpts opts, void* platform) {
    const uint16_t max_input_hid_desc_size = opts.usb_highspeed ? 0x02FF : 0x3F;

    memset(ctx, 0, sizeof(*ctx));
    ctx->opts     = opts;
    ctx->platform = platform;
    ctx->ui_mode  = IAPUIMode_Extended;

    ctx->hid_recv_buf = iap_platform_malloc(ctx, HID_BUFFER_SIZE, 0);
    check_ret(ctx->hid_recv_buf != NULL, iap_false);
    ctx->deferred_recv_buf = iap_platform_malloc(ctx, HID_BUFFER_SIZE, 0);
    check_ret(ctx->deferred_recv_buf != NULL, iap_false);
    ctx->send_buf = iap_platform_malloc(ctx, SEND_BUFFER_SIZE, 0);
    check_ret(ctx->send_buf != NULL, iap_false);
    ctx->handling_trans_id    = -1;
    ctx->trans_id_support     = TransIDUnknown;
    ctx->hid_send_staging_buf = iap_platform_malloc(ctx, max_input_hid_desc_size + 1 /* report id */, IAPPlatformMallocFlags_Uncached);
    check_ret(ctx->hid_send_staging_buf != NULL, iap_false);
    ctx->phase = IAPPhase_Connected;
    return iap_true;
}

IAPBool iap_deinit_ctx(struct IAPContext* ctx) {
    if(ctx->artwork.valid) {
        iap_platform_close_artwork(ctx, &ctx->artwork);
    }
    iap_platform_free(ctx, ctx->hid_send_staging_buf);
    iap_platform_free(ctx, ctx->hid_recv_buf);
    iap_platform_free(ctx, ctx->deferred_recv_buf);
    iap_platform_free(ctx, ctx->send_buf);
    return iap_true;
}

#define read_request(Type)                                                      \
    const struct Type* request = iap_span_read(request_span, sizeof(*request)); \
    check_ret(request != NULL, -IAPAckStatus_EBadParameter);

#define alloc_response_extra(Type, extra)                                             \
    struct Type* response = iap_span_alloc(response_span, sizeof(*response) + extra); \
    check_ret(response != NULL, -IAPAckStatus_EOutOfResource);

#define alloc_response(Type) alloc_response_extra(Type, 0)

static uint32_t play_stage_change_notification_set_mask_to_type_mask(uint32_t mask) {
    uint32_t ret = 0;
    if(mask & IAPStatusChangeNotificationBits_Basic) {
        ret |= 1 << IAPStatusChangeNotificationType_PlaybackStopped |
               1 << IAPStatusChangeNotificationType_PlaybackFEWSeekStop |
               1 << IAPStatusChangeNotificationType_PlaybackREWSeekStop;
    }
    if(mask & IAPStatusChangeNotificationBits_Extended) {
        ret |= 1 << IAPStatusChangeNotificationType_PlaybackStatusExtended;
    }
    if(mask & IAPStatusChangeNotificationBits_TrackIndex) {
        ret |= 1 << IAPStatusChangeNotificationType_TrackIndex;
    }
    if(mask & IAPStatusChangeNotificationBits_TrackTimeOffsetMSec) {
        ret |= 1 << IAPStatusChangeNotificationType_TrackTimeOffsetMSec;
    }
    if(mask & IAPStatusChangeNotificationBits_TrackTimeOffsetSec) {
        ret |= 1 << IAPStatusChangeNotificationType_TrackTimeOffsetSec;
    }
    if(mask & IAPStatusChangeNotificationBits_PlaybackEngineContentsChanged) {
        ret |= 1 << IAPStatusChangeNotificationType_PlaybackEngineContentsChanged;
    }
    return ret;
}

static IAPBool send_artwork_chunk_cb(struct IAPContext* ctx);

static IAPBool send_artwork_chunk(struct IAPContext* ctx) {
    struct IAPSpan request = _iap_get_buffer_for_send_payload(ctx);
    if(ctx->artwork_chunk_index == 0) {
        struct IAPRetTrackArtworkDataFirstPayload* payload = iap_span_alloc(&request, sizeof(*payload));

        payload->index                = swap_16(ctx->artwork_chunk_index);
        payload->pixel_format         = ctx->artwork.color ? IAPArtworkPixelFormats_RGB565LE : IAPArtworkPixelFormats_Mono;
        payload->pixel_width          = swap_16(ctx->artwork.width);
        payload->pixel_height         = swap_16(ctx->artwork.height);
        payload->inset_top_left_x     = 0;
        payload->inset_top_left_y     = 0;
        payload->inset_bottom_right_x = payload->pixel_width;
        payload->inset_bottom_right_y = payload->pixel_height;
        payload->stride               = swap_32(ctx->artwork.width * 2); /* TODO: support stride */
    } else {
        struct IAPRetTrackArtworkDataSubsequenctPayload* payload = iap_span_alloc(&request, sizeof(*payload));

        payload->index = swap_16(ctx->artwork_chunk_index);
    }
    struct IAPSpan artwork;
    size_t         copy_size = 0;
    IAPBool        more      = iap_true; /* a single-report first chunk holds none of the image */
    if(!ctx->opts.artwork_single_report || ctx->artwork_chunk_index != 0) {
        check_ret(iap_platform_get_artwork_ptr(ctx, &ctx->artwork, &artwork), iap_false);
        check_ret(iap_span_read(&artwork, ctx->artwork_cursor) != NULL, iap_false); /* skip already read chunk */
        copy_size = min((ctx->opts.artwork_single_report ? 48 : request.size), artwork.size);
        memcpy(iap_span_alloc(&request, copy_size), iap_span_read(&artwork, copy_size), copy_size);
        more = artwork.size > 0;
    }
    check_ret(_iap_send_packet(ctx, ctx->artwork_data_lingo, ctx->artwork_data_command, ctx->artwork_trans_id, request.ptr), iap_false);
    if(more) {
        /* more to send, ask to call again */
        ctx->artwork_cursor += copy_size;
        ctx->artwork_chunk_index += 1;
        ctx->on_send_complete = send_artwork_chunk_cb;
        print("track artwork left %zu bytes", artwork.size);
    } else {
        /* finished, free artwork */
        check_ret(iap_platform_close_artwork(ctx, &ctx->artwork), iap_false);
        ctx->artwork.valid = iap_false;
        print("track artwork done");
    }
    return iap_true;
}

static IAPBool send_db_record_cb(struct IAPContext* ctx);

/* A cover that is let go of whatever way its transfer ends: one left open
 * made every later cover request refused. A cover and a stream of records
 * go out through the one on_send_complete, so a request for either, a
 * CancelCommand or a new identification ends both. (After PodBox's
 * df287ce13f and 7299768e57.) */
static void end_transfers(struct IAPContext* ctx) {
    if(ctx->on_send_complete == send_artwork_chunk_cb || ctx->on_send_complete == send_db_record_cb) {
        ctx->on_send_complete = NULL;
    }
    ctx->db_retrieve_remaining = 0;
    ctx->artwork_trans_id      = -1;
    if(ctx->artwork.valid) {
        iap_platform_close_artwork(ctx, &ctx->artwork);
        ctx->artwork.valid = iap_false;
    }
}

/* a chunk that can't be sent, as when the track changed under the
 * transfer, ends it */
static IAPBool send_artwork_chunk_cb(struct IAPContext* ctx) {
    if(send_artwork_chunk(ctx)) {
        return iap_true;
    }
    end_transfers(ctx);
    return iap_false;
}

static int32_t start_artwork_data(struct IAPContext* ctx, struct IAPSpan* request_span, IAPBool ext) {
    read_request(IAPGetTrackArtworkDataPayload);
    check_ret(request->format_id == 0, -IAPAckStatus_EBadParameter);
    /* the transfer under way ended by this one */
    end_transfers(ctx);

    check_ret(iap_platform_open_artwork(ctx, swap_32(request->track_index), &ctx->artwork), -IAPAckStatus_EBadParameter);
    ctx->artwork.valid       = iap_true;
    ctx->artwork_cursor      = 0;
    ctx->artwork_chunk_index = 0;
    ctx->artwork_trans_id    = ctx->handling_trans_id;
    if(ext) {
        ctx->artwork_data_lingo   = IAPLingoID_ExtendedInterface;
        ctx->artwork_data_command = IAPExtendedInterfaceCommandID_RetTrackArtworkData;
    } else {
        ctx->artwork_data_lingo   = IAPLingoID_DisplayRemote;
        ctx->artwork_data_command = IAPDisplayRemoteCommandID_RetTrackArtworkData;
    }
    check_ret(send_artwork_chunk_cb(ctx), -IAPAckStatus_ECommandFailed);
    return 0;
}

static int32_t ipod_ack(uint16_t command, enum IAPAckStatus status, struct IAPSpan* response_span, uint16_t ret) {
    alloc_response(IAPIPodAckPayload);
    response->status = status;
    response->id     = command;
    return ret;
}

static int32_t ipod_ack_ext(uint16_t command, enum IAPAckStatus status, struct IAPSpan* response_span) {
    alloc_response(IAPExtendedIPodAckPayload);
    response->id     = swap_16(command);
    response->status = status;
    return IAPExtendedInterfaceCommandID_IPodAck;
}

static IAPBool write_db_record_payload(struct IAPContext* ctx, uint8_t type, uint32_t index, struct IAPSpan* span) {
    char record_buf[256];
    check_ret(iap_platform_db_get_record(ctx, type, index, record_buf, sizeof(record_buf)), iap_false);

    struct IAPReturnCategorizedDatabaseRecordsPayload* response = iap_span_alloc(span, sizeof(*response));
    check_ret(response != NULL, iap_false);
    response->index = swap_32(index);

    const size_t len = strlen(record_buf);
    check_ret(iap_span_append(span, record_buf, len + 1), iap_false);
    return iap_true;
}

static IAPBool send_db_record_cb(struct IAPContext* ctx) {
    if(ctx->db_retrieve_remaining == 0) {
        return iap_true;
    }

    struct IAPSpan payload = _iap_get_buffer_for_send_payload(ctx);
    check_ret(write_db_record_payload(ctx, ctx->db_retrieve_type, ctx->db_retrieve_index, &payload), iap_false);

    ctx->db_retrieve_index     += 1;
    ctx->db_retrieve_remaining -= 1;
    if(ctx->db_retrieve_remaining > 0) {
        ctx->on_send_complete = send_db_record_cb;
    }
    check_ret(_iap_send_packet(ctx, IAPLingoID_ExtendedInterface, IAPExtendedInterfaceCommandID_ReturnCategorizedDatabaseRecords,
                               ctx->db_retrieve_trans_id, payload.ptr),
              iap_false);
    return iap_true;
}

/* a Simple Remote's Repeat Setting Advance: Off, All, One, as a stock iPod's
 * Settings go and as the serial path advances (iap_repeat_next()); its
 * Shuffle Setting Advance is the platform's, iap_platform_advance_shuffle_setting() */
static uint8_t next_repeat_setting(uint8_t current) {
    switch(current) {
    case IAPIPodStateRepeatSettingState_Off:
        return IAPIPodStateRepeatSettingState_All;
    case IAPIPodStateRepeatSettingState_All:
        return IAPIPodStateRepeatSettingState_One;
    default:
        return IAPIPodStateRepeatSettingState_Off;
    }
}

/* SetShuffle's and SetRepeat's payload: the mode, then the Restore on Exit
 * byte, which may be left out; the mode then lasts after the accessory
 * detaches, as the serial path takes it (apps/iap/iap-lingo4.c) */
static IAPBool read_mode_setting(struct IAPSpan* span, uint8_t* mode, IAPBool* restore_on_exit) {
    uint8_t restore = 0;
    check_ret(iap_span_read_8(span, mode), iap_false);
    if(span->size > 0) {
        iap_span_read_8(span, &restore);
    }
    *restore_on_exit = restore != 0;
    return iap_true;
}

static IAPBool transition_idps_to_auth_cb(struct IAPContext* ctx);

static int32_t handle_command(struct IAPContext* ctx, uint8_t lingo, uint16_t command, struct IAPSpan* request_span, struct IAPSpan* response_span) {
    switch(lingo) {
    case IAPLingoID_General:
        switch(command) {
        case IAPGeneralCommandID_Identify: {
            ctx->phase = IAPPhase_Authed;
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_RequestExtendedInterfaceMode: {
            alloc_response(IAPReturnExtendedInterfaceModePayload);
            response->is_ext_mode = ctx->ui_mode == IAPUIMode_Extended ? 1 : 0;
            return IAPGeneralCommandID_ReturnExtendedInterfaceMode;
        } break;
        case IAPGeneralCommandID_EnterExtendedInterfaceMode: {
            ctx->ui_mode = IAPUIMode_Extended;
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_ExitExtendedInterfaceMode: {
            ctx->ui_mode = IAPUIMode_Standard;
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_IdentifyDeviceLingoes: {
            read_request(IAPIdentifyDeviceLingoesPayload);
            switch(swap_32(request->options) & IAPIdentifyDeviceLingoesOptions_AuthMask) {
            case IAPIdentifyDeviceLingoesOptions_NoAuth:
            case IAPIdentifyDeviceLingoesOptions_DeferAuth:
                ctx->phase = IAPPhase_Authed;
                break;
            case IAPIdentifyDeviceLingoesOptions_ImmediateAuth:
                ctx->on_send_complete = transition_idps_to_auth_cb;
                break;
            default:
                return -IAPAckStatus_EBadParameter;
            }
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_StartIDPS: {
            end_transfers(ctx);
            ctx->idps_samprs_count     = 0;
            ctx->on_send_complete      = NULL;
            ctx->phase                 = IAPPhase_IDPS;
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_GetUIMode: {
            alloc_response(IAPSetUIModePayload);
            response->ui_mode = ctx->ui_mode;
            return IAPGeneralCommandID_RetUIMode;
        } break;
        case IAPGeneralCommandID_CancelCommand: {
            read_request(IAPCancelCommandPayload);
            end_transfers(ctx);
            ctx->on_send_complete      = NULL;
            (void)request;
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_RequestIPodName: {
            // Note:  This should be pulled from .rockbox/playername.txt
            char ipod_name[32] = "Rockbox";
            int fd = open_utf8(ROCKBOX_DIR "/playername.txt", O_RDONLY);
            if (fd >= 0) {
                read_line(fd, ipod_name, sizeof(ipod_name));
                close(fd);
                ipod_name[sizeof(ipod_name)-1] = 0;
            }

            check_ret(
                iap_span_append(response_span,
                                ipod_name,
                                strlen(ipod_name) + 1),
                -IAPAckStatus_EOutOfResource
            );

            return IAPGeneralCommandID_ReturnIPodName;
        } break;
        case IAPGeneralCommandID_RequestIPodSoftwareVersion: {
            alloc_response(IAPReturnIPodSoftwareVersionPayload);
            response->major    = 2;
            response->minor    = 0;
            response->revision = 4;
            return IAPGeneralCommandID_ReturnIPodSoftwareVersion;
        } break;
        case IAPGeneralCommandID_RequestIPodSerialNum: {
            check_ret(iap_platform_get_ipod_serial_num(ctx, response_span), -IAPAckStatus_ECommandFailed);
            return IAPGeneralCommandID_ReturnIPodSerialNum;
        } break;
        case IAPGeneralCommandID_RequestIPodModelNum: {
            static const char model_num[] = "MC293";
            check_ret(iap_span_write_32(response_span, 0x00130200U), -IAPAckStatus_EOutOfResource);
            check_ret(iap_span_append(response_span, model_num, sizeof(model_num)), -IAPAckStatus_EOutOfResource);
            return IAPGeneralCommandID_ReturnIPodModelNum;
        } break;
        case IAPGeneralCommandID_RequestTransportMaxPayloadSize: {
            alloc_response(IAPReturnTransportMaxPayloadSizePayload);
            response->max_payload_size = swap_16(HID_BUFFER_SIZE - 1 /*sync*/ - 1 /*sof*/ - 3 /*length*/ - 1 /*checksum*/);
            return IAPGeneralCommandID_ReturnTransportMaxPayloadSize;
        } break;
        case IAPGeneralCommandID_RequestLingoProtocolVersion: {
            static const struct {
                uint8_t major;
                uint8_t minor;
            } table[] = {
                [IAPLingoID_General]            = {1, 9},
                [IAPLingoID_Microphone]         = {1, 1},
                [IAPLingoID_SimpleRemote]       = {1, 4},
                [IAPLingoID_DisplayRemote]      = {1, 5},
                [IAPLingoID_ExtendedInterface]  = {1, 14},
                [IAPLingoID_AccessoryPower]     = {1, 1},
                [IAPLingoID_USBHostMode]        = {1, 0},
                [IAPLingoID_RFTuner]            = {1, 1},
                [IAPLingoID_AccessoryEqualizer] = {1, 0},
                [IAPLingoID_Sports]             = {1, 1},
                [IAPLingoID_DigitalAudio]       = {1, 3},
                [IAPLingoID_Storage]            = {1, 2},
                [IAPLingoID_IPodOut]            = {1, 0},
                [IAPLingoID_Location]           = {1, 0},
            };

            read_request(IAPRequestLingoProtocolVersionPayload);
            check_ret(request->lingo < array_size(table), -IAPAckStatus_EBadParameter);

            alloc_response(IAPReturnLingoProtocolVersionPayload);
            response->lingo = request->lingo;
            response->major = table[request->lingo].major;
            response->minor = table[request->lingo].minor;
            return IAPGeneralCommandID_ReturnLingoProtocolVersion;
        } break;
        case IAPGeneralCommandID_GetIPodOptions: {
            alloc_response(IAPRetIPodOptionsPayload);
            response->state = swap_64((uint64_t)IAPRetIPodOptionsState_SetiPodPreferencesSupport);
            return IAPGeneralCommandID_RetIPodOptions;
        } break;
        case IAPGeneralCommandID_GetIPodPreferences: {
            read_request(IAPGetIPodPreferencesPayload);
            alloc_response(IAPRetIPodPreferencesPayload);
            response->class_id   = request->class_id;
            response->setting_id = (request->class_id == IAPIPodPereferenceClassID_LineOutUsage)
                                       ? IAPIPodPreferenceLineOutUsageSettingID_Used
                                       : 0;
            return IAPGeneralCommandID_RetIPodPreferences;
        } break;
        case IAPGeneralCommandID_SetIPodPreferences: {
            read_request(IAPSetIPodPreferencesPayload);
            /* TODO: handle preferences */
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_SetUIMode: {
            read_request(IAPSetUIModePayload);
            ctx->ui_mode = request->ui_mode;
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_GetIPodOptionsForLingo: {
            read_request(IAPGetIPodOptionsForLingoPayload);
            alloc_response(IAPRetIPodOptionsForLingoPayload);
            response->lingo_id = request->lingo_id;
            switch(request->lingo_id) {
            case IAPLingoID_General:
                response->bits = swap_64((uint64_t)IAPRetIPodOptionsForLingoGeneralBits_LineOutUsage |
                                         (uint64_t)IAPRetIPodOptionsForLingoGeneralBits_DeviceNotification |
                                         (uint64_t)IAPRetIPodOptionsForLingoGeneralBits_PauseOnRemovalControl);
                break;
            case IAPLingoID_SimpleRemote:
                response->bits = swap_64((uint64_t)IAPRetIPodOptionsForLingoSimpleRemoteBits_ContextSpecificControls |
                                         (uint64_t)IAPRetIPodOptionsForLingoSimpleRemoteBits_AudioMediaControls);
                break;
            case IAPLingoID_DisplayRemote:
                response->bits = swap_64((uint64_t)IAPRetIPodOptionsForLingoDisplayRemoteBits_UIVolumeControl |
                                         (uint64_t)IAPRetIPodOptionsForLingoDisplayRemoteBits_AbsoluteVolumeControl);
                break;
            case IAPLingoID_ExtendedInterface:
                response->bits = swap_64((uint64_t)IAPRetIPodOptionsForLingoExtendedInterfaceBits_DisplayImages |
                                         (uint64_t)IAPRetIPodOptionsForLingoExtendedInterfaceBits_CategoryListAccess |
                                         (uint64_t)IAPRetIPodOptionsForLingoExtendedInterfaceBits_PlayControl);
                break;
            case IAPLingoID_DigitalAudio:
                response->bits = swap_64((uint64_t)IAPRetIPodOptionsForLingoDigitalAudioBits_SampleRateCapsFIDToken);
                break;
            case IAPLingoID_Storage:
                response->bits = 0;
                break;
            case IAPLingoID_USBHostMode:
            case IAPLingoID_RFTuner:
            case IAPLingoID_Sports:
            case IAPLingoID_IPodOut:
            case IAPLingoID_Location: { /* not supported */
                return -IAPAckStatus_EBadParameter;
            }
            default:
                return -IAPAckStatus_EBadParameter;
            }
            return IAPGeneralCommandID_RetIPodOptionsForLingo;
        } break;
        case IAPGeneralCommandID_GetSupportedEventNotification: {
            alloc_response(IAPRetSupportedEventNotificationPayload);
            response->mask = swap_64((uint64_t)IAPSetEventNotificationEvents_FlowControl);
            return IAPGeneralCommandID_RetSupportedEventNotification;
        } break;
        case IAPGeneralCommandID_SetAvailableCurrent: {
            read_request(IAPSetAvailableCurrentPayload);
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_SetEventNotification: {
            read_request(IAPSetEventNotificationPayload);
            ctx->event_notification_mask = swap_64(request->mask);
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_GetEventNotification: {
            alloc_response(IAPRetEventNotificationPayload);
            response->mask = swap_64(ctx->event_notification_mask);
            return IAPGeneralCommandID_RetEventNotification;
        } break;
        case IAPGeneralCommandID_SetInternalBatteryChargingState: {
            read_request(IAPInternalBatteryChargingStatePayload);
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_RequestApplicationLaunch: {
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_GetNowPlayingApplicationBundleName: {
            static const char bundle[] = "com.apple.mobileipod";
            check_ret(iap_span_append(response_span, bundle, sizeof(bundle)), -IAPAckStatus_EOutOfResource);
            return IAPGeneralCommandID_RetNowPlayingApplicationBundleName;
        } break;
        case IAPGeneralCommandID_GetLocalizationInfo: {
            read_request(IAPGetLocalizationInfoPayload);
            const char* val     = NULL;
            size_t      val_len = 0;
            if(request->type == IAPLocalicationInfoType_Language) {
                val     = "en";
                val_len = sizeof("en");
            } else if(request->type == IAPLocalicationInfoType_Region) {
                val     = "US";
                val_len = sizeof("US");
            } else {
                return -IAPAckStatus_EBadParameter;
            }
            alloc_response(IAPRetLocalizationInfoPayload);
            response->type = request->type;
            check_ret(iap_span_append(response_span, val, val_len), -IAPAckStatus_EOutOfResource);
            return IAPGeneralCommandID_RetLocalizationInfo;
        } break;
        }
        break;
    case IAPLingoID_SimpleRemote:
        switch(command) {
        case IAPSimpleRemoteCommandID_ContextButtonStatus: {
            response_span->ptr = NULL;

            uint8_t bits[4] = {0};
            for(int i = 0; i < 4 && request_span->size > 0; i += 1) {
                iap_span_read_8(request_span, &bits[i]);
            }
            const struct IAPContextButtons         released = parse_context_button_bits(bits, &ctx->context_button_state);
            const struct IAPPlatformPendingControl pending  = {
                 .req_command = command,
                 .ack_command = -1,
                 .trans_id    = ctx->handling_trans_id,
                 .lingo       = lingo,
            };
            const struct {
                IAPBool                 released;
                enum IAPPlatformControl control;
            } table[] = {
                {released.play_pause, IAPPlatformControl_TogglePlayPause},
                {released.volume_up, IAPPlatformControl_VolumeUp},
                {released.volume_down, IAPPlatformControl_VolumeDown},
                {released.next_track, IAPPlatformControl_Next},
                {released.prev_track, IAPPlatformControl_Prev},
                {released.next_album, IAPPlatformControl_NextAlbum},
                {released.prev_album, IAPPlatformControl_PrevAlbum},
                {released.stop, IAPPlatformControl_Stop},
                {released.play, IAPPlatformControl_Play},
                {released.pause, IAPPlatformControl_Pause},
                {released.mute_toggle, IAPPlatformControl_ToggleMute},
                {released.next_chapter, IAPPlatformControl_NextAlbum},
                {released.prev_chapter, IAPPlatformControl_PrevAlbum},
                {released.next_playlist, IAPPlatformControl_NextPlaylist},
                {released.prev_playlist, IAPPlatformControl_PrevPlaylist},
            };
            for(size_t i = 0; i < array_size(table); i += 1) {
                if(table[i].released) {
                    iap_platform_control(ctx, table[i].control, pending);
                }
            }
            if(released.shuffle_advance) {
                check_act(iap_platform_advance_shuffle_setting(ctx), return 0);
            }
            if(released.repeat_advance) {
                uint8_t current;
                check_act(iap_platform_get_repeat_setting(ctx, &current), return 0);
                check_act(iap_platform_set_repeat_setting(ctx, next_repeat_setting(current), iap_false), return 0);
            }
            return 0;
        } break;
        }
        break;
    case IAPLingoID_DisplayRemote:
        switch(command) {
        case IAPDisplayRemoteCommandID_GetCurrentEQProfileIndex: {
            alloc_response(IAPRetCurrentEQProfileIndexPayload);
            response->index = 0;
            return IAPDisplayRemoteCommandID_RetCurrentEQProfileIndex;
        } break;
        case IAPDisplayRemoteCommandID_SetCurrentEQProfileIndex: {
            read_request(IAPSetCurrentEQProfileIndexPayload);
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPDisplayRemoteCommandID_IPodAck);
        } break;
        case IAPDisplayRemoteCommandID_GetNumEQProfiles: {
            alloc_response(IAPRetNumEQProfilesPayload);
            response->count = swap_32(1);
            return IAPDisplayRemoteCommandID_RetNumEQProfiles;
        } break;
        case IAPDisplayRemoteCommandID_GetIndexedEQProfileName: {
            read_request(IAPGetIndexedEQProfileNamePayload);
            check_ret(swap_32(request->index) == 0, -IAPAckStatus_EBadParameter);
            static const char eq_name[] = "Flat";
            check_ret(iap_span_append(response_span, eq_name, sizeof(eq_name)), -IAPAckStatus_EOutOfResource);
            return IAPDisplayRemoteCommandID_RetIndexedEQProfileName;
        } break;
        case IAPDisplayRemoteCommandID_SetRemoteEventNotification: {
            read_request(IAPSetRemoteEventNotificationPayload);
            ctx->notifications_3         = 0;
            ctx->enabled_notifications_3 = swap_32(request->mask);
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPDisplayRemoteCommandID_IPodAck);
        } break;
        case IAPDisplayRemoteCommandID_GetRemoteEventStatus: {
            alloc_response(IAPRetRemoteEventStatusPayload);
            response->mask = swap_32(ctx->notifications_3);
            return IAPDisplayRemoteCommandID_RetRemoteEventStatus;
        } break;
        case IAPDisplayRemoteCommandID_GetIPodStateInfo: {
            read_request(IAPGetIPodStateInfoPayload);
            check_ret(response_span->size >= sizeof(struct IAPIPodStatePayload), -IAPAckStatus_EOutOfResource);
            ((struct IAPIPodStatePayload*)response_span->ptr)->type = request->type;
            switch(request->type) {
            case IAPIPodStateType_TrackTimePositionMSec: {
                struct IAPPlatformPlayStatus status;
                check_ret(iap_platform_get_play_status(ctx, &status), -IAPAckStatus_ECommandFailed);
                alloc_response(IAPIPodStateTrackTimePositionMSecPayload);
                response->position_ms = swap_32(status.track_pos_ms);
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_TrackPlaybackIndex: {
                struct IAPPlatformPlayStatus status;
                check_ret(iap_platform_get_play_status(ctx, &status), -IAPAckStatus_ECommandFailed);
                alloc_response(IAPIPodStateTrackPlaybackIndexPayload);
                response->index = swap_32(status.track_index);
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_ChapterIndex: {
                struct IAPPlatformPlayStatus status;
                check_ret(iap_platform_get_play_status(ctx, &status), -IAPAckStatus_ECommandFailed);
                alloc_response(IAPIPodStateChapterIndexPayload);
                response->index = swap_32(status.track_index);
                /* no chapters */
                response->chapter_count = 0;
                response->chapter_index = -1;
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_PlayStatus: {
                struct IAPPlatformPlayStatus status;
                check_ret(iap_platform_get_play_status(ctx, &status), -IAPAckStatus_ECommandFailed);
                alloc_response(IAPIPodStatePlayStatusPayload);
                response->status = status.state; /* TODO: convert enum */
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_Volume: {
                struct IAPPlatformVolumeStatus status;
                check_ret(iap_platform_get_volume(ctx, &status), -IAPAckStatus_ECommandFailed);
                alloc_response(IAPIPodStateVolumePayload);
                response->mute_state = status.muted;
                response->ui_volume  = status.volume;
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_Power: {
                struct IAPPlatformPowerStatus status;
                check_ret(iap_platform_get_power_status(ctx, &status), -IAPAckStatus_ECommandFailed);
                alloc_response(IAPIPodStatePowerPayload);
                response->power_state   = status.state; /* TODO: convert enum */
                response->battery_level = status.battery_level;
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_EQSetting: {
                alloc_response(IAPIPodStateEQSettingPayload);
                /* no eq setting support yet */
                response->eq_index = 0;
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_ShuffleSetting: {
                alloc_response(IAPIPodStateShuffleSettingPayload);
                check_ret(iap_platform_get_shuffle_setting(ctx, &response->shuffle_state), -IAPAckStatus_ECommandFailed);
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_RepeatSetting: {
                alloc_response(IAPIPodStateRepeatSettingPayload);
                check_ret(iap_platform_get_repeat_setting(ctx, &response->repeat_state), -IAPAckStatus_ECommandFailed);
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_DateTimeSetting: {
                struct IAPDateTime time;
                check_ret(iap_platform_get_date_time(ctx, &time), -IAPAckStatus_ECommandFailed);
                alloc_response(IAPIPodStateDateTimeSettingPayload);
                response->year   = swap_16(time.year);
                response->month  = time.month;
                response->day    = time.day;
                response->hour   = time.hour;
                response->minute = time.minute;
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_AlarmSetting: {
                alloc_response(IAPIPodStateAlarmSettingPayload);
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_BacklightLevel: {
                alloc_response(IAPIPodStateBacklightLevelPayload);
                check_ret(iap_platform_get_backlight_level(ctx, &response->level), -IAPAckStatus_ECommandFailed);
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_HoldSwitchState: {
                IAPBool state;
                check_ret(iap_platform_get_hold_switch_state(ctx, &state), -IAPAckStatus_ECommandFailed);
                alloc_response(IAPIPodStateHoldSwitchStatePayload);
                response->state = state;
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_SoundCheckState: {
                alloc_response(IAPIPodStateSoundCheckStatePayload);
                response->state = 0; /* no sound check */
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_AudiobookSpeeed: {
                alloc_response(IAPIPodStateAudiobookSpeeedPayload);
                response->speed = IAPIPodStateAudiobookSpeeed_Normal;
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_TrackTimePositionSec: {
                struct IAPPlatformPlayStatus status;
                check_ret(iap_platform_get_play_status(ctx, &status), -IAPAckStatus_ECommandFailed);
                alloc_response(IAPIPodStateTrackTimePositionSecPayload);
                response->position_s = swap_16(status.track_pos_ms / 1000);
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_AbsoluteVolume: {
                struct IAPPlatformVolumeStatus status;
                check_ret(iap_platform_get_volume(ctx, &status), -IAPAckStatus_ECommandFailed);
                alloc_response(IAPIPodStateAbsoluteVolumePayload);
                response->mute_state      = status.muted;
                response->ui_volume       = status.volume;
                response->absolute_volume = status.volume;
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_TrackCaps: {
                struct IAPPlatformPlayStatus status;
                check_ret(iap_platform_get_play_status(ctx, &status), -IAPAckStatus_ECommandFailed);
                alloc_response(IAPIPodStateTrackCapsPayload);
                response->caps = swap_32(status.track_caps);
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            case IAPIPodStateType_PlaybackEngineContents: {
                struct IAPPlatformPlayStatus status;
                check_ret(iap_platform_get_play_status(ctx, &status), -IAPAckStatus_ECommandFailed);
                alloc_response(IAPIPodStatePlaybackEngineContentsPayload);
                response->count = swap_32(status.track_count);
                return IAPDisplayRemoteCommandID_RetIPodStateInfo;
            } break;
            default:
                warn("invalid request type 0x%02" PRIX8, request->type);
                return -IAPAckStatus_EBadParameter;
            }
        } break;
        case IAPDisplayRemoteCommandID_SetIPodStateInfo: {
            uint8_t state_type = 0;
            check_ret(iap_span_read_8(request_span, &state_type), -IAPAckStatus_EBadParameter);
            check_ret(state_type <= IAPIPodStateType_PlaybackEngineContents, -IAPAckStatus_EBadParameter);
            switch(state_type) {
            case IAPIPodStateType_TrackPlaybackIndex: {
                uint32_t idx = 0;
                check_ret(iap_span_read_32(request_span, &idx), -IAPAckStatus_EBadParameter);
                check_ret(iap_platform_set_playing_track(ctx, idx), -IAPAckStatus_ECommandFailed);
            } break;
            case IAPIPodStateType_ShuffleSetting: {
                uint8_t val = 0;
                check_ret(iap_span_read_8(request_span, &val), -IAPAckStatus_EBadParameter);
                check_ret(iap_platform_set_shuffle_setting(ctx, val, iap_false), -IAPAckStatus_ECommandFailed);
            } break;
            case IAPIPodStateType_RepeatSetting: {
                uint8_t val = 0;
                check_ret(iap_span_read_8(request_span, &val), -IAPAckStatus_EBadParameter);
                check_ret(iap_platform_set_repeat_setting(ctx, val, iap_false), -IAPAckStatus_ECommandFailed);
            } break;
            default:
                break;
            }
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPDisplayRemoteCommandID_IPodAck);
        } break;
        case IAPDisplayRemoteCommandID_GetPlayStatus: {
            struct IAPPlatformPlayStatus status;
            check_ret(iap_platform_get_play_status(ctx, &status), -IAPAckStatus_ECommandFailed);
            alloc_response(IAPRetPlayStatusPayload);
            response->state          = status.state; /* TODO: convert enum */
            response->track_index    = swap_32(status.track_index);
            response->track_pos_ms   = swap_32(status.track_pos_ms);
            response->track_total_ms = swap_32(status.track_total_ms);
            return IAPDisplayRemoteCommandID_RetPlayStatus;
        } break;
        case IAPDisplayRemoteCommandID_GetIndexedPlayingTrackInfo: {
            read_request(IAPGetIndexedPlayingTrackInfoPayload);
            check_ret(response_span->size > sizeof(struct IAPRetIndexedPlayingTrackInfoPayload), -IAPAckStatus_EBadParameter);
            ((struct IAPRetIndexedPlayingTrackInfoPayload*)response_span->ptr)->type = request->type;
            switch(request->type) {
            case IAPIndexedPlayingTrackInfoType_TrackCapsInfo: {
                uint32_t                    length;
                uint32_t                    caps;
                struct IAPPlatformTrackInfo info = {.total_ms = &length, .caps = &caps};
                check_ret(iap_platform_get_indexed_track_info(ctx, swap_32(request->track_index), &info), -IAPAckStatus_EBadParameter);
                alloc_response(IAPRetIndexedPlayingTrackInfoTrackCapsInfoPayload);
                response->track_caps     = swap_32(caps);
                response->track_total_ms = swap_32(length);
                response->chapter_count  = 0;
                return IAPDisplayRemoteCommandID_RetIndexedPlayingTrackInfo;
            } break;
            case IAPIndexedPlayingTrackInfoType_ChapterTimeName: {
                alloc_response_extra(IAPRetIndexedPlayingTrackInfoChapterTimeNamePayload, 1);
                response->offset_ms = 0;
                response->name[0]   = '\0';
                return IAPDisplayRemoteCommandID_RetIndexedPlayingTrackInfo;
            } break;
            case IAPIndexedPlayingTrackInfoType_ArtistName: {
                alloc_response(IAPRetIndexedPlayingTrackInfoArtistNamePayload);
                struct IAPPlatformTrackInfo info = {.artist = response_span};
                check_ret(iap_platform_get_indexed_track_info(ctx, swap_32(request->track_index), &info), -IAPAckStatus_EBadParameter);
                return IAPDisplayRemoteCommandID_RetIndexedPlayingTrackInfo;
            } break;
            case IAPIndexedPlayingTrackInfoType_AlbumName: {
                alloc_response(IAPRetIndexedPlayingTrackInfoAlbumNamePayload);
                struct IAPPlatformTrackInfo info = {.album = response_span};
                check_ret(iap_platform_get_indexed_track_info(ctx, swap_32(request->track_index), &info), -IAPAckStatus_EBadParameter);
                return IAPDisplayRemoteCommandID_RetIndexedPlayingTrackInfo;
            } break;
            case IAPIndexedPlayingTrackInfoType_GenreName: {
                alloc_response_extra(IAPRetIndexedPlayingTrackInfoGenreNamePayload, 1);
                response->name[0] = '\0';
                return IAPDisplayRemoteCommandID_RetIndexedPlayingTrackInfo;
            } break;
            case IAPIndexedPlayingTrackInfoType_TrackTitle: {
                alloc_response(IAPRetIndexedPlayingTrackInfoTrackTitlePayload);
                struct IAPPlatformTrackInfo info = {.title = response_span};
                check_ret(iap_platform_get_indexed_track_info(ctx, swap_32(request->track_index), &info), -IAPAckStatus_EBadParameter);
                return IAPDisplayRemoteCommandID_RetIndexedPlayingTrackInfo;
            } break;
            case IAPIndexedPlayingTrackInfoType_ComposerName: {
                alloc_response(IAPRetIndexedPlayingTrackInfoComposerNamePayload);
                struct IAPPlatformTrackInfo info = {.composer = response_span};
                check_ret(iap_platform_get_indexed_track_info(ctx, swap_32(request->track_index), &info), -IAPAckStatus_EBadParameter);
                return IAPDisplayRemoteCommandID_RetIndexedPlayingTrackInfo;
            } break;
            case IAPIndexedPlayingTrackInfoType_Lyrics: {
                alloc_response_extra(IAPRetIndexedPlayingTrackInfoLyricsPayload, 1);
                response->info_bits = 0;
                response->index     = 0;
                response->lyrics[0] = '\0';
                return IAPDisplayRemoteCommandID_RetIndexedPlayingTrackInfo;
            } break;
            case IAPIndexedPlayingTrackInfoType_ArtworkCount: {
                uint32_t                    caps = 0;
                struct IAPPlatformTrackInfo info = {.caps = &caps};
                check_ret(iap_platform_get_indexed_track_info(ctx, swap_32(request->track_index), &info), -IAPAckStatus_EBadParameter);
                alloc_response_extra(IAPRetIndexedPlayingTrackInfoArtworkCountPayload, sizeof(struct IAPArtworkCount));
                response->data[0].format = 0;
                response->data[0].count  = (caps & IAPIPodStateTrackCapBits_HasAlbumArts) ? swap_16(1) : 0;
                return IAPDisplayRemoteCommandID_RetIndexedPlayingTrackInfo;
            } break;
            }
        } break;
        case IAPDisplayRemoteCommandID_GetArtworkFormats: {
            alloc_response(IAPArtworkFormat);
            response->format_id    = 0;
            response->pixel_format = IAP_COLOR_ARTWORK ? IAPArtworkPixelFormats_RGB565LE : IAPArtworkPixelFormats_Mono;
            response->image_width  = swap_16(IAP_ARTWORK_WIDTH);
            response->image_height = swap_16(IAP_ARTWORK_HEIGHT);
            return IAPDisplayRemoteCommandID_RetArtworkFormats;
        } break;
        case IAPDisplayRemoteCommandID_GetNumPlayingTracks: {
            struct IAPPlatformPlayStatus status;
            check_ret(iap_platform_get_play_status(ctx, &status), -IAPAckStatus_ECommandFailed);
            alloc_response(IAPRetNumPlayingTracksPayload);
            response->num_playing_tracks = swap_32(status.track_count);
            return IAPDisplayRemoteCommandID_RetNumPlayingTracks;
        } break;
        case IAPDisplayRemoteCommandID_GetTrackArtworkData: {
            const int32_t ret = start_artwork_data(ctx, request_span, iap_false);
            check_ret(ret == 0, ret);
            /* responded in send_artwork_chunk_cb, no need to do it here */
            response_span->ptr = NULL;
            return 0;
        } break;
        case IAPDisplayRemoteCommandID_GetPowerBatteryState: {
            struct IAPPlatformPowerStatus status;
            check_ret(iap_platform_get_power_status(ctx, &status), -IAPAckStatus_ECommandFailed);
            alloc_response(IAPRetPowerBatteryStatePayload);
            response->power_state   = status.state; /* TODO: convert enum */
            response->battery_level = status.battery_level;
            return IAPDisplayRemoteCommandID_RetPowerBatteryState;
        } break;
        case IAPDisplayRemoteCommandID_GetSoundCheckState: {
            alloc_response(IAPRetSoundCheckStatePayload);
            response->sound_check_status = 0;
            return IAPDisplayRemoteCommandID_RetSoundCheckState;
        } break;
        case IAPDisplayRemoteCommandID_SetSoundCheckState: {
            uint8_t status = 0;
            check_ret(iap_span_read_8(request_span, &status), -IAPAckStatus_EBadParameter);
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPDisplayRemoteCommandID_IPodAck);
        } break;
        case IAPDisplayRemoteCommandID_SetCurrentPlayingTrack: {
            read_request(IAPSetCurrentPlayingTrackPayload);
            check_ret(iap_platform_set_playing_track(ctx, swap_32(request->index)), -IAPAckStatus_ECommandFailed);
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPDisplayRemoteCommandID_IPodAck);
        } break;
        case IAPDisplayRemoteCommandID_GetTrackArtworkTimes: {
            read_request(IAPGetTrackArtworkTimesPayload);
            const uint16_t count = swap_16(request->artwork_count);
            check_ret(count == 0 || count == 1, -IAPAckStatus_ECommandFailed, "not implemented");

            void* payload = iap_span_alloc(response_span, sizeof(uint32_t) * count);
            check_ret(payload != NULL, iap_false);
            memset(payload, 0, sizeof(uint32_t) * count);
            return IAPDisplayRemoteCommandID_RetTrackArtworkTimes;
        } break;
        }
        break;
    case IAPLingoID_ExtendedInterface:
        switch(command) {
        case IAPExtendedInterfaceCommandID_GetCurrentPlayingTrackChapterInfo: {
            alloc_response(IAPReturnCurrentPlayingTrackChapterInfoPayload);
            /* no chapters */
            response->count = 0;
            response->index = -1;
            return IAPExtendedInterfaceCommandID_ReturnCurrentPlayingTrackChapterInfo;
        } break;
        case IAPExtendedInterfaceCommandID_GetAudiobookSpeed: {
            alloc_response(IAPRetAudiobookSpeedPayload);
            response->speed = IAPIPodStateAudiobookSpeeed_Normal;
            return IAPExtendedInterfaceCommandID_RetAudiobookSpeed;
        } break;
        case IAPExtendedInterfaceCommandID_SetAudiobookSpeed: {
            uint8_t speed = 0;
            check_ret(iap_span_read_8(request_span, &speed), -IAPAckStatus_EBadParameter);
            return ipod_ack_ext(command, IAPAckStatus_Success, response_span);
        } break;
        case IAPExtendedInterfaceCommandID_GetIndexedPlayingTrackInfo: {
            read_request(IAPExtendedGetIndexedPlayingTrackInfoPayload);
            check_ret(response_span->size > sizeof(struct IAPExtendedRetIndexedPlayingTrackInfoPayload), -IAPAckStatus_EBadParameter);
            ((struct IAPExtendedRetIndexedPlayingTrackInfoPayload*)response_span->ptr)->type = request->type;
            switch(request->type) {
            case IAPExtendedIndexedPlayingTrackInfoType_TrackCapsInfo: {
                uint32_t                    length;
                uint32_t                    caps;
                struct IAPPlatformTrackInfo info = {.total_ms = &length, .caps = &caps};
                check_ret(iap_platform_get_indexed_track_info(ctx, swap_32(request->track_index), &info), -IAPAckStatus_EBadParameter);
                alloc_response(IAPExtendedRetIndexedPlayingTrackInfoTrackCapsInfoPayload);
                response->track_caps     = swap_32(caps);
                response->track_total_ms = swap_32(length);
                response->chapter_count  = 0;
                return IAPExtendedInterfaceCommandID_ReturnIndexedPlayingTrackInfo;
            } break;
            case IAPExtendedIndexedPlayingTrackInfoType_PodcastName: {
                alloc_response_extra(IAPExtendedRetIndexedPlayingTrackInfoPodcastNamePayload, 1);
                response->name[0] = '\0';
                return IAPExtendedInterfaceCommandID_ReturnIndexedPlayingTrackInfo;
            } break;
            case IAPExtendedIndexedPlayingTrackInfoType_TrackReleaseDate: {
                struct IAPDateTime          time;
                struct IAPPlatformTrackInfo info = {.release_date = &time};
                check_ret(iap_platform_get_indexed_track_info(ctx, swap_32(request->track_index), &info), -IAPAckStatus_EBadParameter);
                alloc_response(IAPExtendedRetIndexedPlayingTrackInfoTrackReleaseDatePayload);
                response->seconds = time.seconds;
                response->minutes = time.minute;
                response->hours   = time.hour;
                response->day     = time.day;
                response->month   = time.month;
                response->year    = swap_16(time.year);
                response->weekday = 0; /* TODO: set weekday? */
                return IAPExtendedInterfaceCommandID_ReturnIndexedPlayingTrackInfo;
            } break;
            case IAPExtendedIndexedPlayingTrackInfoType_TrackDescription: {
                alloc_response_extra(IAPExtendedRetIndexedPlayingTrackInfoTrackDescriptionPayload, 1);
                response->info_bits      = 0;
                response->index          = 0;
                response->description[0] = '\0';
                return IAPExtendedInterfaceCommandID_ReturnIndexedPlayingTrackInfo;
            } break;
            case IAPExtendedIndexedPlayingTrackInfoType_TrackSongLyrics: {
                alloc_response_extra(IAPExtendedRetIndexedPlayingTrackInfoTrackSongLyricsPayload, 1);
                response->info_bits = 0;
                response->index     = 0;
                response->lyrics[0] = '\0';
                return IAPExtendedInterfaceCommandID_ReturnIndexedPlayingTrackInfo;
            } break;
            case IAPExtendedIndexedPlayingTrackInfoType_TrackGenre: {
                alloc_response_extra(IAPExtendedRetIndexedPlayingTrackInfoTrackGenrePayload, 1);
                response->genre[0] = '\0';
                return IAPExtendedInterfaceCommandID_ReturnIndexedPlayingTrackInfo;
            } break;
            case IAPExtendedIndexedPlayingTrackInfoType_TrackComposer: {
                alloc_response(IAPExtendedRetIndexedPlayingTrackInfoTrackComposerPayload);
                struct IAPPlatformTrackInfo info = {.composer = response_span};
                check_ret(iap_platform_get_indexed_track_info(ctx, swap_32(request->track_index), &info), -IAPAckStatus_EBadParameter);
                return IAPExtendedInterfaceCommandID_ReturnIndexedPlayingTrackInfo;
            } break;
            case IAPExtendedIndexedPlayingTrackInfoType_TrackArtworkCount: {
                uint32_t                    caps = 0;
                struct IAPPlatformTrackInfo info = {.caps = &caps};
                check_ret(iap_platform_get_indexed_track_info(ctx, swap_32(request->track_index), &info), -IAPAckStatus_EBadParameter);
                alloc_response_extra(IAPExtendedRetIndexedPlayingTrackInfoTrackArtworkCountPayload, sizeof(struct IAPArtworkCount));
                response->data[0].format = 0;
                response->data[0].count  = (caps & IAPIPodStateTrackCapBits_HasAlbumArts) ? swap_16(1) : 0;
                return IAPExtendedInterfaceCommandID_ReturnIndexedPlayingTrackInfo;
            } break;
            default:
                warn("invalid request type 0x%02" PRIX8, request->type);
                return -IAPAckStatus_EBadParameter;
            }
        } break;
        case IAPExtendedInterfaceCommandID_GetArtworkFormats: {
            /* same as DisplayRemote::GetArtworkFormats */
            const int32_t ret = handle_command(ctx, IAPLingoID_DisplayRemote, IAPDisplayRemoteCommandID_GetArtworkFormats, request_span, response_span);
            check_ret(ret == IAPDisplayRemoteCommandID_RetArtworkFormats, ret);
            return IAPExtendedInterfaceCommandID_RetArtworkFormats;
        } break;
        case IAPExtendedInterfaceCommandID_GetTrackArtworkData: {
            const int32_t ret = start_artwork_data(ctx, request_span, iap_true);
            check_ret(ret == 0, ret);
            /* responded in send_artwork_chunk_cb, no need to do it here */
            response_span->ptr = NULL;
            return 0;
        } break;
        case IAPExtendedInterfaceCommandID_RequestProtocolVersion: {
            uint8_t* payload = iap_span_alloc(response_span, 2);
            check_ret(payload != NULL, -IAPAckStatus_ECommandFailed);
            payload[0] = 1;
            payload[1] = 14;
            return IAPExtendedInterfaceCommandID_ReturnProtocolVersion;
        } break;
        case IAPExtendedInterfaceCommandID_RequestIPodName: {
            const int32_t ret = handle_command(ctx, IAPLingoID_General, IAPGeneralCommandID_RequestIPodName, request_span, response_span);
            return ret == IAPGeneralCommandID_ReturnIPodName ? IAPExtendedInterfaceCommandID_ReturnIPodName : ret;
        } break;
        case IAPExtendedInterfaceCommandID_ResetDBSelection: {
            check_ret(iap_platform_db_reset(ctx, 0), -IAPAckStatus_ECommandFailed);
            return ipod_ack_ext(command, IAPAckStatus_Success, response_span);
        } break;
        case IAPExtendedInterfaceCommandID_SelectDBRecord: {
            read_request(IAPSelectDBRecord);
            check_ret(iap_platform_db_select(ctx, request->type, swap_32(request->index)), -IAPAckStatus_EBadParameter);
            return ipod_ack_ext(command, IAPAckStatus_Success, response_span);
        } break;
        case IAPExtendedInterfaceCommandID_GetNumberCategorizedDBRecords: {
            read_request(IAPGetNumberCategorizedDBRecordsPayload);
            uint32_t count = 0;
            check_ret(iap_platform_db_get_count(ctx, request->type, &count), -IAPAckStatus_EBadParameter);
            alloc_response(IAPReturnNumberCategorizedDBRecordsPayload);
            response->count = swap_32(count);
            return IAPExtendedInterfaceCommandID_ReturnNumberCategorizedDBRecords;
        } break;
        case IAPExtendedInterfaceCommandID_RetrieveCategorizedDatabaseRecords: {
            read_request(IAPRetrieveCategorizedDatabaseRecordsPayload);
            const uint32_t start       = swap_32(request->index);
            const uint32_t req_count   = swap_32(request->count);
            uint32_t       total_count = 0;
            check_ret(iap_platform_db_get_count(ctx, request->type, &total_count), -IAPAckStatus_EBadParameter);
            check_ret(req_count != 0 && start < total_count, -IAPAckStatus_EBadParameter);
            end_transfers(ctx);

            const uint32_t avail      = total_count - start;
            const uint32_t send_count = (req_count == 0xFFFFFFFFu || req_count > avail) ? avail : req_count;
            check_ret(write_db_record_payload(ctx, request->type, start, response_span), -IAPAckStatus_ECommandFailed);

            ctx->db_retrieve_type      = request->type;
            ctx->db_retrieve_index     = start + 1;
            ctx->db_retrieve_remaining = send_count - 1;
            ctx->db_retrieve_trans_id  = ctx->handling_trans_id;
            if(ctx->db_retrieve_remaining > 0) {
                ctx->on_send_complete = send_db_record_cb;
            }
            return IAPExtendedInterfaceCommandID_ReturnCategorizedDatabaseRecords;
        } break;
        case IAPExtendedInterfaceCommandID_GetPlayStatus: {
            struct IAPPlatformPlayStatus status;
            check_ret(iap_platform_get_play_status(ctx, &status), -IAPAckStatus_ECommandFailed);
            alloc_response(IAPExtendedRetPlayStatusPayload);
            response->state          = status.state; /* TODO: convert enum */
            response->track_pos_ms   = swap_32(status.track_pos_ms);
            response->track_total_ms = swap_32(status.track_total_ms);
            return IAPExtendedInterfaceCommandID_ReturnPlayStatus;
        } break;
        case IAPExtendedInterfaceCommandID_GetCurrentPlayingTrackIndex: {
            struct IAPPlatformPlayStatus status;
            check_ret(iap_platform_get_play_status(ctx, &status), -IAPAckStatus_ECommandFailed);
            alloc_response(IAPReturnCurrentPlayingTrackIndexPayload);
            response->index = swap_32(status.state == IAPIPodStatePlayStatus_PlaybackStopped ? (uint32_t)-1 : status.track_index);
            return IAPExtendedInterfaceCommandID_ReturnCurrentPlayingTrackIndex;
        } break;
        case IAPExtendedInterfaceCommandID_GetIndexedPlayingTrackTitle: {
            read_request(IAPGetIndexedPlayingTrackStringPayload);
            struct IAPPlatformTrackInfo info = {.title = response_span};
            check_ret(iap_platform_get_indexed_track_info(ctx, swap_32(request->index), &info), -IAPAckStatus_ECommandFailed);
            return IAPExtendedInterfaceCommandID_ReturnIndexedPlayingTrackTitle;
        } break;
        case IAPExtendedInterfaceCommandID_GetIndexedPlayingTrackArtistName: {
            read_request(IAPGetIndexedPlayingTrackStringPayload);
            struct IAPPlatformTrackInfo info = {.artist = response_span};
            check_ret(iap_platform_get_indexed_track_info(ctx, swap_32(request->index), &info), -IAPAckStatus_ECommandFailed);
            return IAPExtendedInterfaceCommandID_ReturnIndexedPlayingTrackArtistName;
        } break;
        case IAPExtendedInterfaceCommandID_GetIndexedPlayingTrackAlbumName: {
            read_request(IAPGetIndexedPlayingTrackStringPayload);
            struct IAPPlatformTrackInfo info = {.album = response_span};
            check_ret(iap_platform_get_indexed_track_info(ctx, swap_32(request->index), &info), -IAPAckStatus_ECommandFailed);
            return IAPExtendedInterfaceCommandID_ReturnIndexedPlayingTrackAlbumName;
        } break;
        case IAPExtendedInterfaceCommandID_SetPlayStatusChangeNotification: {
            if(request_span->size == sizeof(struct IAPSetPlayStatusChangeNotification1BytePayload)) {
                read_request(IAPSetPlayStatusChangeNotification1BytePayload);
                ctx->notifications_4 = 0;
                if(request->enable) {
                    ctx->enabled_notifications_4 = 1 << IAPStatusChangeNotificationType_PlaybackStopped |
                                                   1 << IAPStatusChangeNotificationType_TrackIndex |
                                                   1 << IAPStatusChangeNotificationType_PlaybackFEWSeekStop |
                                                   1 << IAPStatusChangeNotificationType_PlaybackREWSeekStop |
                                                   1 << IAPStatusChangeNotificationType_TrackTimeOffsetMSec |
                                                   1 << IAPStatusChangeNotificationType_ChapterIndex;
                } else {
                    ctx->enabled_notifications_4 = 0;
                }
            } else if(request_span->size == sizeof(struct IAPSetPlayStatusChangeNotification4BytesPayload)) {
                read_request(IAPSetPlayStatusChangeNotification4BytesPayload);
                ctx->enabled_notifications_4 = play_stage_change_notification_set_mask_to_type_mask(swap_32(request->mask));
            }
            return ipod_ack_ext(command, IAPAckStatus_Success, response_span);
        } break;
        case IAPExtendedInterfaceCommandID_PlayCurrentSelection: {
            read_request(IAPPlayCurrentSelectionPayload);
            ctx->db_retrieve_remaining = 0;
            if(ctx->on_send_complete == send_db_record_cb) {
                ctx->on_send_complete = NULL;
            }
            const struct IAPPlatformPendingControl pending = {
                .req_command = command,
                .ack_command = IAPExtendedInterfaceCommandID_IPodAck,
                .trans_id    = ctx->handling_trans_id,
                .lingo       = lingo,
            };
            iap_platform_db_play_selection(ctx, swap_32(request->track_index), pending);
            response_span->ptr = NULL;
            return 0;
        } break;
        case IAPExtendedInterfaceCommandID_PlayControl: {
            read_request(IAPPlayControlPayload);
            static const int enum_table[][2] = {
                {IAPPlayControlCode_TogglePlayPause, IAPPlatformControl_TogglePlayPause},
                {IAPPlayControlCode_Stop, IAPPlatformControl_Stop},
                {IAPPlayControlCode_NextTrack, IAPPlatformControl_Next},
                {IAPPlayControlCode_PrevTrack, IAPPlatformControl_Prev},
                {IAPPlayControlCode_StartFF, -1},
                {IAPPlayControlCode_StartRew, -1},
                {IAPPlayControlCode_EndFFRew, -1},
                {IAPPlayControlCode_Next, IAPPlatformControl_Next},
                {IAPPlayControlCode_Prev, IAPPlatformControl_Prev},
                {IAPPlayControlCode_Play, IAPPlatformControl_Play},
                {IAPPlayControlCode_Pause, IAPPlatformControl_Pause},
                {IAPPlayControlCode_NextChapter, IAPPlatformControl_NextAlbum},
                {IAPPlayControlCode_PrevChapter, IAPPlatformControl_PrevAlbum},
                {IAPPlayControlCode_ResumeIPod, -1},
            };
            int control = -1;
            for(size_t i = 0; i < array_size(enum_table); i += 1) {
                if(enum_table[i][0] == request->code) {
                    control = enum_table[i][1];
                    break;
                }
            }
            if(control >= 0) {
                const struct IAPPlatformPendingControl pending = {
                    .req_command = command,
                    .ack_command = IAPExtendedInterfaceCommandID_IPodAck,
                    .trans_id    = ctx->handling_trans_id,
                    .lingo       = lingo,
                };
                iap_platform_control(ctx, control, pending);
                response_span->ptr = NULL;
                return 0;
            }
            return ipod_ack_ext(command, IAPAckStatus_Success, response_span);
        } break;
        case IAPExtendedInterfaceCommandID_GetShuffle: {
            alloc_response(IAPReturnShufflePayload);
            check_ret(iap_platform_get_shuffle_setting(ctx, &response->mode), -IAPAckStatus_ECommandFailed);
            return IAPExtendedInterfaceCommandID_ReturnShuffle;
        } break;
        case IAPExtendedInterfaceCommandID_SetShuffle: {
            uint8_t mode;
            IAPBool restore_on_exit;
            check_ret(read_mode_setting(request_span, &mode, &restore_on_exit), -IAPAckStatus_EBadParameter);
            check_ret(iap_platform_set_shuffle_setting(ctx, mode, restore_on_exit), -IAPAckStatus_ECommandFailed);
            return ipod_ack_ext(command, IAPAckStatus_Success, response_span);
        } break;
        case IAPExtendedInterfaceCommandID_GetRepeat: {
            alloc_response(IAPReturnRepeatPayload);
            check_ret(iap_platform_get_repeat_setting(ctx, &response->mode), -IAPAckStatus_ECommandFailed);
            return IAPExtendedInterfaceCommandID_ReturnRepeat;
        } break;
        case IAPExtendedInterfaceCommandID_SetRepeat: {
            uint8_t mode;
            IAPBool restore_on_exit;
            check_ret(read_mode_setting(request_span, &mode, &restore_on_exit), -IAPAckStatus_EBadParameter);
            check_ret(iap_platform_set_repeat_setting(ctx, mode, restore_on_exit), -IAPAckStatus_ECommandFailed);
            return ipod_ack_ext(command, IAPAckStatus_Success, response_span);
        } break;
        case IAPExtendedInterfaceCommandID_SetDisplayImage: {
            /* TODO: pass downloaded image to user */
            return ipod_ack_ext(command, IAPAckStatus_Success, response_span);
        } break;
        case IAPExtendedInterfaceCommandID_GetMonoDisplayImageLimits: {
            alloc_response(IAPReturnMonoDisplayImageLimitsPayload);
            response->max_width    = swap_16(320);
            response->max_height   = swap_16(240);
            response->pixel_format = IAPArtworkPixelFormats_Mono;
            return IAPExtendedInterfaceCommandID_ReturnMonoDisplayImageLimits;
        } break;
        case IAPExtendedInterfaceCommandID_GetNumPlayingTracks: {
            struct IAPPlatformPlayStatus status;
            check_ret(iap_platform_get_play_status(ctx, &status), -IAPAckStatus_ECommandFailed);
            alloc_response(IAPRetNumPlayingTracksPayload);
            response->num_playing_tracks = swap_32(status.track_count);
            return IAPExtendedInterfaceCommandID_ReturnNumPlayingTracks;
        } break;
        case IAPExtendedInterfaceCommandID_SetCurrentPlayingTrack: {
            read_request(IAPSetCurrentPlayingTrackPayload);
            check_ret(iap_platform_set_playing_track(ctx, swap_32(request->index)), -IAPAckStatus_ECommandFailed);
            return ipod_ack_ext(command, IAPAckStatus_Success, response_span);
        } break;
        case IAPExtendedInterfaceCommandID_GetTrackArtworkTimes: {
            read_request(IAPGetTrackArtworkTimesPayload);
            const uint16_t req_count = swap_16(request->artwork_count);
            const uint16_t count     = req_count > 1 ? 1 : req_count;
            /* response span is not word-aligned: never store through a
             * uint32_t pointer here, which on the ARM7TDMI writes the
             * aligned word around the address, over the response */
            uint8_t* offsets = iap_span_alloc(response_span, sizeof(uint32_t) * count);
            check_ret(offsets != NULL, -IAPAckStatus_ECommandFailed);
            memset(offsets, 0, sizeof(uint32_t) * count);
            return IAPExtendedInterfaceCommandID_RetTrackArtworkTimes;
        } break;
        case IAPExtendedInterfaceCommandID_SelectSortDBRecord: {
            read_request(IAPSelectDBRecord);
            check_ret(iap_platform_db_select(ctx, request->type, swap_32(request->index)), -IAPAckStatus_EBadParameter);
            return ipod_ack_ext(command, IAPAckStatus_Success, response_span);
        } break;
        case IAPExtendedInterfaceCommandID_ResetDBSelectionHierarchy: {
            read_request(IAPResetDBSelectionHierarchyPayload);
            check_ret(iap_platform_db_reset(ctx, request->selection), -IAPAckStatus_EBadParameter);
            return ipod_ack_ext(command, IAPAckStatus_Success, response_span);
        } break;
        case IAPExtendedInterfaceCommandID_GetDBITunesInfo: {
            read_request(IAPGetDBITunesInfoPayload);
            switch(request->metadata_type) {
            case IAPITunesMetadataType_UID: {
                alloc_response(IAPRetDBITunesInfoUIDPayload);
                response->metadata_type = request->metadata_type;
                memcpy(response->uid, "ROCKWHEL", sizeof(response->uid));
            } break;
            case IAPITunesMetadataType_LastSyncDate: {
                alloc_response(IAPRetDBITunesInfoLastSyncDatePayload);
                response->metadata_type = request->metadata_type;
                response->seconds       = 0;
                response->minute        = 0;
                response->hour          = 0;
                response->day           = 1;
                response->month         = 1;
                response->year          = swap_16(2026);
            } break;
            case IAPITunesMetadataType_AudioTrackCount: {
                uint32_t count = 0;
                iap_platform_db_get_count(ctx, IAPDatabaseType_Track, &count);
                alloc_response(IAPRetDBITunesInfoCountPayload);
                response->metadata_type = request->metadata_type;
                response->count         = swap_32(count);
            } break;
            case IAPITunesMetadataType_AudiobookCount: {
                uint32_t count = 0;
                iap_platform_db_get_count(ctx, IAPDatabaseType_Audiobook, &count);
                alloc_response(IAPRetDBITunesInfoCountPayload);
                response->metadata_type = request->metadata_type;
                response->count         = swap_32(count);
            } break;
            case IAPITunesMetadataType_VideoTrackCount:
            case IAPITunesMetadataType_PhotoCount: {
                alloc_response(IAPRetDBITunesInfoCountPayload);
                response->metadata_type = request->metadata_type;
                response->count         = 0;
            } break;
            default:
                return -IAPAckStatus_EBadParameter;
            }
            return IAPExtendedInterfaceCommandID_RetDBITunesInfo;
        } break;
        case IAPExtendedInterfaceCommandID_GetColorDisplayImageLimits: {
            alloc_response(IAPColorDisplayImageLimit);
            response->max_width    = swap_16(320);
            response->max_height   = swap_16(240);
            response->pixel_format = IAPArtworkPixelFormats_RGB565LE;
            return IAPExtendedInterfaceCommandID_ReturnColorDisplayImageLimits;
        } break;
        case IAPExtendedInterfaceCommandID_GetArtworkTimes: {
            uint8_t id_type = 0;
            check_ret(iap_span_read_8(request_span, &id_type), -IAPAckStatus_EBadParameter);
            if(id_type == IAPGetArtworkTrackIDType_UID) {
                const struct {
                    uint8_t  uid[8];
                    uint16_t format_id;
                    uint16_t artwork_index;
                    uint16_t artwork_count;
                } __attribute__((packed))* uid_req = iap_span_read(request_span, 14);
                check_ret(uid_req != NULL, -IAPAckStatus_EBadParameter);
                const uint16_t req_count = swap_16(uid_req->artwork_count);
                const uint16_t count     = req_count > 1 ? 1 : req_count;
                struct IAPRetArtworkTimesUIDPayload* resp = iap_span_alloc(response_span, sizeof(*resp) + sizeof(uint32_t) * count);
                check_ret(resp != NULL, -IAPAckStatus_EOutOfResource);
                resp->id_type = id_type;
                memcpy(resp->uid, uid_req->uid, sizeof(resp->uid));
                memset(resp->offsets_ms, 0, sizeof(uint32_t) * count);
                return IAPExtendedInterfaceCommandID_RetArtworkTimes;
            } else if(id_type == IAPGetArtworkTrackIDType_PlaybackListIndex ||
                      id_type == IAPGetArtworkTrackIDType_DatabaseIndex) {
                const struct {
                    uint32_t index;
                    uint16_t format_id;
                    uint16_t artwork_index;
                    uint16_t artwork_count;
                } __attribute__((packed))* idx_req = iap_span_read(request_span, 10);
                check_ret(idx_req != NULL, -IAPAckStatus_EBadParameter);
                const uint16_t req_count = swap_16(idx_req->artwork_count);
                const uint16_t count     = req_count > 1 ? 1 : req_count;
                struct IAPRetArtworkTimesIndexPayload* resp = iap_span_alloc(response_span, sizeof(*resp) + sizeof(uint32_t) * count);
                check_ret(resp != NULL, -IAPAckStatus_EOutOfResource);
                resp->id_type = id_type;
                resp->index   = idx_req->index;
                memset(resp->offsets_ms, 0, sizeof(uint32_t) * count);
                return IAPExtendedInterfaceCommandID_RetArtworkTimes;
            }
            return -IAPAckStatus_EBadParameter;
        } break;
        }
        break;
    case IAPLingoID_DigitalAudio:
        switch(command) {
        case IAPDigitalAudioCommandID_AccessoryAck: {
            read_request(IAPAccAckPayload);
            response_span->ptr = NULL;
            if(request->id == IAPDigitalAudioCommandID_TrackNewAudioAttributes) {
                check_ret(ctx->waiting_for_audio_attrs_ack, 0, "unexpected ack");
                /* of the attributes sent last, not of others before them */
                check_ret(ctx->audio_attrs_trans_id < 0 || ctx->handling_trans_id < 0 ||
                              ctx->handling_trans_id == ctx->audio_attrs_trans_id,
                          0, "ack of other attributes");
                ctx->waiting_for_audio_attrs_ack = iap_false;
            }
            check_ret(request->status == IAPAckStatus_Success, 0);
            return 0;
        } break;
        case IAPDigitalAudioCommandID_RetAccessorySampleRateCaps: {
            check_ret(iap_platform_on_acc_samprs_received(ctx, request_span), -IAPAckStatus_ECommandFailed);
            response_span->ptr = NULL; /* no response */
            return 0;
        } break;
        case IAPDigitalAudioCommandID_SetVideoDelay: {
            read_request(IAPSetVideoDelayPayload);
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPDigitalAudioCommandID_IPodAck);
        } break;
        }
        break;
    case IAPLingoID_Storage:
        switch(command) {
        case IAPStorageCommandID_GetIPodCaps: {
            alloc_response(IAPIPodRetIPodCapsPayload);
            response->total_space    = swap_64(64ULL * 1024ULL * 1024ULL * 1024ULL);
            response->max_file_size  = swap_32(1024U * 1024U);
            response->max_write_size = swap_16(512U);
            memset(response->reserved, 0, sizeof(response->reserved));
            response->major_version  = 1;
            response->minor_version  = 2;
            return IAPStorageCommandID_RetIPodCaps;
        } break;
        case IAPStorageCommandID_GetIPodFreeSpace: {
            alloc_response(IAPRetIPodFreeSpacePayload);
            response->free_space = swap_64(16ULL * 1024ULL * 1024ULL * 1024ULL);
            return IAPStorageCommandID_RetIPodFreeSpace;
        } break;
        case IAPStorageCommandID_OpenIPodFeatureFile: {
            alloc_response(IAPRetIPodFileHandlePayload);
            response->handle = 0;
            return IAPStorageCommandID_RetIPodFileHandle;
        } break;
        case IAPStorageCommandID_WriteIPodFileData: {
            read_request(IAPWriteIPodFileDataPayload);
            alloc_response(IAPStorageIPodAckPayload);
            response->status = IAPAckStatus_Success;
            response->id     = (uint8_t)command;
            response->handle = request->handle;
            return IAPStorageCommandID_IPodAck;
        } break;
        case IAPStorageCommandID_CloseIPodFile: {
            read_request(IAPCloseIPodFilePayload);
            alloc_response(IAPStorageIPodAckPayload);
            response->status = IAPAckStatus_Success;
            response->id     = (uint8_t)command;
            response->handle = request->handle;
            return IAPStorageCommandID_IPodAck;
        } break;
        case IAPStorageCommandID_AccessoryAck: {
            read_request(IAPStorageAccessoryAckPayload);
            response_span->ptr = NULL;
            return 0;
        } break;
        case IAPStorageCommandID_RetAccessoryCaps: {
            read_request(IAPStorageRetAccessoryCapsPayload);
            response_span->ptr = NULL;
            return 0;
        } break;
        }
        break;
    }

    return -IAPAckStatus_EUnknownID;
}

static IAPBool transition_idps_to_auth_cb(struct IAPContext* ctx) {
    print("starting accessory authentication");
    ctx->phase = IAPPhase_Auth;
    check_ret(_iap_send_packet(ctx, IAPLingoID_General, IAPGeneralCommandID_GetAccessoryAuthenticationInfo, _iap_next_trans_id(ctx), _iap_get_buffer_for_send_payload(ctx).ptr), iap_false);
    return iap_true;
}

static int32_t handle_in_connected(struct IAPContext* ctx, uint8_t lingo, uint16_t command, struct IAPSpan* request_span, struct IAPSpan* response_span) {
    switch(lingo) {
    case IAPLingoID_General:
        switch(command) {
        case IAPGeneralCommandID_Identify: {
            ctx->phase = IAPPhase_Authed;
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_IdentifyDeviceLingoes: {
            read_request(IAPIdentifyDeviceLingoesPayload);
            switch(swap_32(request->options) & IAPIdentifyDeviceLingoesOptions_AuthMask) {
            case IAPIdentifyDeviceLingoesOptions_NoAuth:
            case IAPIdentifyDeviceLingoesOptions_DeferAuth:
                ctx->phase = IAPPhase_Authed;
                break;
            case IAPIdentifyDeviceLingoesOptions_ImmediateAuth:
                ctx->on_send_complete = transition_idps_to_auth_cb;
                break;
            default:
                warn("unsupported option 0x%04" PRIX32, swap_32(request->options));
                return -IAPAckStatus_EBadParameter;
            }
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_StartIDPS: {
            end_transfers(ctx);
            ctx->idps_samprs_count     = 0;
            ctx->on_send_complete      = NULL;
            ctx->phase                 = IAPPhase_IDPS;
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_RequestExtendedInterfaceMode:
        case IAPGeneralCommandID_EnterExtendedInterfaceMode:
        case IAPGeneralCommandID_ExitExtendedInterfaceMode:
        case IAPGeneralCommandID_RequestIPodName:
        case IAPGeneralCommandID_RequestIPodSoftwareVersion:
        case IAPGeneralCommandID_RequestIPodSerialNum:
        case IAPGeneralCommandID_RequestIPodModelNum:
        case IAPGeneralCommandID_RequestLingoProtocolVersion:
        case IAPGeneralCommandID_RequestTransportMaxPayloadSize:
        case IAPGeneralCommandID_GetIPodOptions:
        case IAPGeneralCommandID_GetIPodPreferences:
        case IAPGeneralCommandID_SetIPodPreferences:
        case IAPGeneralCommandID_GetUIMode:
        case IAPGeneralCommandID_SetUIMode:
        case IAPGeneralCommandID_GetIPodOptionsForLingo:
        case IAPGeneralCommandID_GetSupportedEventNotification:
        case IAPGeneralCommandID_SetAvailableCurrent:
        case IAPGeneralCommandID_SetEventNotification:
        case IAPGeneralCommandID_GetEventNotification:
        case IAPGeneralCommandID_SetInternalBatteryChargingState:
        case IAPGeneralCommandID_RequestApplicationLaunch:
        case IAPGeneralCommandID_GetNowPlayingApplicationBundleName:
        case IAPGeneralCommandID_GetLocalizationInfo:
            return handle_command(ctx, lingo, command, request_span, response_span);
        }
        break;
    }
    return -IAPAckStatus_EBadParameter;
}

static int32_t handle_in_idps(struct IAPContext* ctx, uint8_t lingo, uint16_t command, struct IAPSpan* request_span, struct IAPSpan* response_span) {
    switch(lingo) {
    case IAPLingoID_General:
        switch(command) {
        case IAPGeneralCommandID_StartIDPS: {
            end_transfers(ctx);
            ctx->idps_samprs_count     = 0;
            ctx->on_send_complete      = NULL;
            return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
        } break;
        case IAPGeneralCommandID_RequestExtendedInterfaceMode:
        case IAPGeneralCommandID_EnterExtendedInterfaceMode:
        case IAPGeneralCommandID_ExitExtendedInterfaceMode:
        case IAPGeneralCommandID_RequestIPodName:
        case IAPGeneralCommandID_RequestIPodSoftwareVersion:
        case IAPGeneralCommandID_RequestIPodSerialNum:
        case IAPGeneralCommandID_RequestIPodModelNum:
        case IAPGeneralCommandID_RequestLingoProtocolVersion:
        case IAPGeneralCommandID_RequestTransportMaxPayloadSize:
        case IAPGeneralCommandID_GetIPodOptions:
        case IAPGeneralCommandID_GetIPodPreferences:
        case IAPGeneralCommandID_SetIPodPreferences:
        case IAPGeneralCommandID_GetUIMode:
        case IAPGeneralCommandID_SetUIMode:
        case IAPGeneralCommandID_GetIPodOptionsForLingo:
        case IAPGeneralCommandID_GetSupportedEventNotification:
        case IAPGeneralCommandID_SetAvailableCurrent:
        case IAPGeneralCommandID_SetEventNotification:
        case IAPGeneralCommandID_GetEventNotification:
        case IAPGeneralCommandID_SetInternalBatteryChargingState:
        case IAPGeneralCommandID_RequestApplicationLaunch:
        case IAPGeneralCommandID_GetNowPlayingApplicationBundleName:
        case IAPGeneralCommandID_GetLocalizationInfo:
            return handle_command(ctx, lingo, command, request_span, response_span);
        case IAPGeneralCommandID_SetFIDTokenValues: {
            const int ret = _iap_hanlde_set_fid_token_values(ctx, request_span, response_span);
            check_ret(ret == 0, ret);
            return IAPGeneralCommandID_AckFIDTokenValues;
        } break;
        case IAPGeneralCommandID_EndIDPS: {
            read_request(IAPEndIDPSPayload);
            check_ret(request->status == IAPEndIDPSStatus_Success, -IAPAckStatus_ECommandFailed);
            ctx->on_send_complete = transition_idps_to_auth_cb;
            alloc_response(IAPIDPSStatusPayload);
            response->status = IAPIDPSStatus_Success;
            return IAPGeneralCommandID_IDPSStatus;
        } break;
        }
        break;
    }
    return -IAPAckStatus_EBadParameter;
}

static IAPBool send_auth_challenge_sig_cb(struct IAPContext* ctx) {
    check_ret(ctx->phase == IAPPhase_Auth, iap_false);
    struct IAPSpan                     request_span = _iap_get_buffer_for_send_payload(ctx);
    struct IAPGetAccAuthSigPayload2p0* request      = iap_span_alloc(&request_span, sizeof(*request));
    check_ret(request != NULL, iap_false);
    /* random, as the accessory is to sign a challenge it can't have
     * signed before: see RetAccessoryAuthenticationSignature */
    iap_platform_get_random(ctx, request->challenge, sizeof(request->challenge));
    request->retry = 1;
    check_ret(_iap_send_packet(ctx, IAPLingoID_General, IAPGeneralCommandID_GetAccessoryAuthenticationSignature, _iap_next_trans_id(ctx), request_span.ptr), iap_false);
    return iap_true;
}

static IAPBool send_sample_rate_caps_cb(struct IAPContext* ctx) {
    struct IAPSpan request = _iap_get_buffer_for_send_payload(ctx);
    check_ret(_iap_send_packet(ctx, IAPLingoID_DigitalAudio, IAPDigitalAudioCommandID_GetAccessorySampleRateCaps, _iap_next_trans_id(ctx), request.ptr), iap_false);
    return iap_true;
}

static IAPBool apply_idps_samprs_cb(struct IAPContext* ctx) {
    struct IAPSpan samprs = {
        .ptr  = (uint8_t*)ctx->idps_samprs,
        .size = ctx->idps_samprs_count * sizeof(ctx->idps_samprs[0]),
    };
    return iap_platform_on_acc_samprs_received(ctx, &samprs);
}

static int32_t handle_in_auth(struct IAPContext* ctx, uint8_t lingo, uint16_t command, struct IAPSpan* request_span, struct IAPSpan* response_span) {
    switch(lingo) {
    case IAPLingoID_General:
        switch(command) {
        case IAPGeneralCommandID_RetAccessoryAuthenticationInfo: {
            const struct IAPRetAccAuthInfoPayload* ver = iap_span_read(request_span, sizeof(*ver));
            check_ret(ver != NULL, -IAPAckStatus_EBadParameter);
            if(ver->protocol_major == 1) {
                print("accessory auth 1.0");
                ctx->on_send_complete = send_auth_challenge_sig_cb;
                alloc_response(IAPAckAccAuthInfoPayload);
                response->status = IAPAckAccAuthInfoStatus_Supported;
                return IAPGeneralCommandID_AckAccessoryAuthenticationInfo;
            }
            const uint8_t* sec = iap_span_read(request_span, 2);
            check_ret(sec != NULL, -IAPAckStatus_EBadParameter);
            const uint8_t cur_sec = sec[0];
            const uint8_t max_sec = sec[1];
            print("accessory cert %" PRIu8 "/%" PRIu8, cur_sec, max_sec);
            /* iap_platform_dump_hex(request_span->ptr, request_span->size); */
            if(cur_sec < max_sec) {
                return ipod_ack(command, IAPAckStatus_Success, response_span, IAPGeneralCommandID_IPodAck);
            } else {
                ctx->on_send_complete = send_auth_challenge_sig_cb;
                alloc_response(IAPAckAccAuthInfoPayload);
                response->status = IAPAckAccAuthInfoStatus_Supported;
                return IAPGeneralCommandID_AckAccessoryAuthenticationInfo;
            }
        } break;
        case IAPGeneralCommandID_RetAccessoryAuthenticationSignature: {
            /* The signature is accepted without being checked. To
             * authenticate the accessory, verify it here: it signs the
             * challenge sent by send_auth_challenge_sig_cb() with the key of
             * the certificate sent in RetAccessoryAuthenticationInfo, which
             * would have to be kept, and checked against Apple's CA. */
            print("accessory signature");
            /* iap_platform_dump_hex(request->ptr, request->size); */

            alloc_response(IAPAckAccAuthSigPayload);
            response->status = IAPAckStatus_Success;

            ctx->phase            = IAPPhase_Authed;
            ctx->on_send_complete = ctx->idps_samprs_count > 0 ? apply_idps_samprs_cb : send_sample_rate_caps_cb;

            return IAPGeneralCommandID_AckAccessoryAuthenticationStatus;
        } break;
        }
        break;
    }
    ctx->phase = IAPPhase_Authed;
    return handle_command(ctx, lingo, command, request_span, response_span);
}

static int32_t build_ipod_ack_response(uint8_t lingo, uint16_t command, uint8_t status, struct IAPSpan* response_span) {
    static int32_t ack_commmand_ids[] = {
        IAPGeneralCommandID_IPodAck,
        -1,
        IAPSimpleRemoteCommandID_IPodAck,
        IAPDisplayRemoteCommandID_IPodAck,
        IAPExtendedInterfaceCommandID_IPodAck,
        -1,
        IAPUSBHostModeCommandID_IPodAck,
        -1,
        -1,
        IAPSportsCommandID_IPodAck,
        IAPDigitalAudioCommandID_IPodAck,
        -1,
        IAPStorageCommandID_IPodAck,
        IAPIPodOutCommandID_IPodAck,
        IAPLocationCommandID_IPodAck,
    };
    check_ret(lingo < array_size(ack_commmand_ids) && ack_commmand_ids[lingo] >= 0, -1);
    switch(lingo) {
    case IAPLingoID_General:
    case IAPLingoID_SimpleRemote:
    case IAPLingoID_DisplayRemote:
    case IAPLingoID_USBHostMode:
    case IAPLingoID_Sports:
    case IAPLingoID_DigitalAudio:
    case IAPLingoID_IPodOut:
    case IAPLingoID_Location: {
        alloc_response(IAPIPodAckPayload);
        response->id     = command;
        response->status = status;
    } break;
    case IAPLingoID_ExtendedInterface: {
        alloc_response(IAPExtendedIPodAckPayload);
        response->id     = swap_16(command);
        response->status = status;
    } break;
    case IAPLingoID_Storage: {
        alloc_response(IAPStorageIPodAckPayload);
        response->id     = command;
        response->status = status;
        response->handle = -1; /* TODO: set proper handle */
    } break;
    }
    return ack_commmand_ids[lingo];
}

static IAPBool handle_packet(struct IAPContext* ctx, const uint8_t* data, size_t size);

IAPBool _iap_feed_packet(struct IAPContext* ctx, const uint8_t* const data, const size_t size) {
    /* the response is built in send_buf, which still holds the rest of a
     * response that needs more reports (only at full speed, with 63-byte
     * reports); a head unit that does not wait for it, as a Volvo XC40 does
     * while records are streamed, would get both corrupted. Hold the
     * request until that response has gone out. */
    if(ctx->send_buf_sending_cursor < ctx->send_buf_sending_range_end) {
        if(ctx->deferred_recv_size == 0 && size <= HID_BUFFER_SIZE) {
            memcpy(ctx->deferred_recv_buf, data, size);
            ctx->deferred_recv_size = size;
            return iap_true;
        }
        warn("request arrived with one already deferred");
    }
    return handle_packet(ctx, data, size);
}

IAPBool _iap_feed_deferred_packet(struct IAPContext* ctx) {
    const size_t size       = ctx->deferred_recv_size;
    ctx->deferred_recv_size = 0;
    return handle_packet(ctx, ctx->deferred_recv_buf, size);
}

static IAPBool handle_packet(struct IAPContext* ctx, const uint8_t* const data, const size_t size) {
    union {
        uint8_t  u8;
        uint16_t u16;
    } buf;
    struct IAPSpan span = {(uint8_t*)data, size};

    /* read sof byte */
    check_ret(iap_span_read_8(&span, &buf.u8), iap_false);
    if(buf.u8 == IAP_SYNC_BYTE) {
        /* skip sync byte */
        check_ret(iap_span_read_8(&span, &buf.u8), iap_false);
    }
    check_ret(buf.u8 == IAP_SOF_BYTE, iap_false, "%x != %x", buf.u8, IAP_SOF_BYTE);
    const uint8_t* const checksum_range_begin = span.ptr;
    /* read size */
    check_ret(iap_span_read_8(&span, &buf.u8), iap_false);
    size_t length;
    if(buf.u8 == 0) {
        /* long packet */
        check_ret(iap_span_read_16(&span, &buf.u16), iap_false);
        length = buf.u16;
    } else {
        length = buf.u8;
    }
    /* we have length, strip span so that it contains lingo,command,payload */
    check_ret(span.size >= length + 1 /* checksum */, iap_false);
    span.size = length;
    /* verify checksum */
    const uint8_t* const checksum_range_end = span.ptr + span.size + 1 /* checksum */;
    uint8_t              checksum           = 0;
    for(const uint8_t* ptr = checksum_range_begin; ptr < checksum_range_end; ptr += 1) {
        checksum += *ptr;
    }
    check_ret(checksum == 0, iap_false);
    iap_platform_log_packet(ctx, iap_true, span.ptr, span.size);
    /* read lingo id */
    check_ret(iap_span_read_8(&span, &buf.u8), iap_false);
    uint8_t lingo = buf.u8;
    /* read command id */
    uint16_t command;
    if(lingo == IAPLingoID_ExtendedInterface) {
        check_ret(iap_span_read_16(&span, &buf.u16), iap_false);
        command = buf.u16;
    } else {
        check_ret(iap_span_read_8(&span, &buf.u8), iap_false);
        command = buf.u8;
    }

    /* now span contains only payload */

    /* request handling */
    /* An accessory may identify again at any time, e.g. after resetting
     * its own iAP stack without re-enumerating (a BMW CIC re-sends
     * StartIDPS), and the way it identifies decides whether it uses
     * transaction IDs. Decide that again, and drop the previous session's
     * notification registrations, its pending TrackNewAudioAttributes
     * acknowledgement and any step queued for when its last reply is sent. */
    const IAPBool identify = lingo == IAPLingoID_General &&
                             (command == IAPGeneralCommandID_StartIDPS ||
                              command == IAPGeneralCommandID_IdentifyDeviceLingoes);
    if(identify && ctx->trans_id_support != TransIDUnknown) {
        end_transfers(ctx);
        ctx->trans_id_support            = TransIDUnknown;
        ctx->enabled_notifications_3     = 0;
        ctx->enabled_notifications_4     = 0;
        ctx->waiting_for_audio_attrs_ack = iap_false;
        ctx->on_send_complete            = NULL;
    }
    if(ctx->trans_id_support == TransIDUnknown) {
        check_ret(lingo == IAPLingoID_General, iap_false);
        if(command == IAPGeneralCommandID_StartIDPS) {
            if(span.size == sizeof(uint16_t)) {
                ctx->trans_id_support = TransIDSupported;
            } else if(span.size == 0) {
                ctx->trans_id_support  = TransIDNotSupported;
                ctx->handling_trans_id = -1;
            } else {
                warn("unexpected StartIDPS size %zu", span.size);
                return iap_false;
            }
        } else if(command == IAPGeneralCommandID_IdentifyDeviceLingoes) {
            if(span.size == sizeof(uint16_t) + sizeof(struct IAPIdentifyDeviceLingoesPayload)) {
                ctx->trans_id_support = TransIDSupported;
            } else if(span.size == sizeof(struct IAPIdentifyDeviceLingoesPayload)) {
                ctx->trans_id_support  = TransIDNotSupported;
                ctx->handling_trans_id = -1;
            } else {
                warn("unexpected IdentifyDeviceLingoes size %zu", span.size);
                return iap_false;
            }
        } else if(command == IAPGeneralCommandID_Identify) {
            if(span.size == sizeof(uint16_t) + sizeof(struct IAPIdentifyPayload) ||
               span.size == sizeof(uint16_t) + sizeof(struct IAPIdentifyHighPowerPayload)) {
                ctx->trans_id_support = TransIDSupported;
            } else if(span.size == sizeof(struct IAPIdentifyPayload) ||
                      span.size == sizeof(struct IAPIdentifyHighPowerPayload)) {
                ctx->trans_id_support  = TransIDNotSupported;
                ctx->handling_trans_id = -1;
            } else {
                warn("unexpected Identify size %zu", span.size);
                return iap_false;
            }
        } else if(command == IAPGeneralCommandID_RequestLingoProtocolVersion ||
                  command == IAPGeneralCommandID_GetIPodOptionsForLingo) {
            if(span.size == sizeof(uint16_t) + sizeof(uint8_t)) {
                ctx->trans_id_support = TransIDSupported;
            } else if(span.size == sizeof(uint8_t)) {
                ctx->trans_id_support  = TransIDNotSupported;
                ctx->handling_trans_id = -1;
            } else {
                warn("unexpected command(%02X:%04X) size %zu", lingo, command, span.size);
                return iap_false;
            }
        } else if(span.size == sizeof(uint16_t)) {
            ctx->trans_id_support = TransIDSupported;
        } else if(span.size == 0) {
            ctx->trans_id_support  = TransIDNotSupported;
            ctx->handling_trans_id = -1;
        } else {
            warn("unexpected initial command(%02X:%04X) size %zu", lingo, command, span.size);
            return iap_false;
        }
    }
    if(ctx->trans_id_support == TransIDSupported) {
        check_ret(iap_span_read_16(&span, &buf.u16), iap_false);
        ctx->handling_trans_id = buf.u16;
    }

    if(ctx->opts.enable_packet_dump) {
        IAP_LOGF("==== acc ====");
        _iap_dump_packet(lingo, command, ctx->handling_trans_id, span);
    }

    struct IAPSpan response = _iap_get_buffer_for_send_payload(ctx);
    int32_t        ret      = handle_command(ctx, lingo, command, &span, &response);
    if(response.ptr == NULL) {
        /* handler disabled response */
        return iap_true;
    }
    if(ret >= 0) {
        /* handled successfully */
        goto respond;
    }
    if(ret != -IAPAckStatus_EUnknownID) {
        /* handled, but error */
        goto error_ack;
    }

    /* not a standard request, try authentication handlers */
    ret      = -IAPAckStatus_EBadParameter;
    response = _iap_get_buffer_for_send_payload(ctx);
    switch(ctx->phase) {
    case IAPPhase_Connected:
        ret = handle_in_connected(ctx, lingo, command, &span, &response);
        break;
    case IAPPhase_IDPS:
        ret = handle_in_idps(ctx, lingo, command, &span, &response);
        break;
    case IAPPhase_Auth:
        ret = handle_in_auth(ctx, lingo, command, &span, &response);
        break;
    }
    if(response.ptr == NULL) {
        /* handler disabled response */
        return iap_true;
    }
    if(ret >= 0) {
        /* handled successfully */
        goto respond;
    }
error_ack:
    /* handling failed, replace response with ipod ack */
    warn("command handling failed 0x%02X(%s):0x%04X", lingo, _iap_lingo_str(lingo), command);
    response = _iap_get_buffer_for_send_payload(ctx);
    ret      = build_ipod_ack_response(lingo, command, -ret, &response);
    check_ret(ret >= 0, iap_false);
respond:
    check_ret(_iap_send_packet(ctx, lingo, ret, ctx->handling_trans_id, response.ptr), iap_false);
    return iap_true;
}

struct IAPSpan _iap_get_buffer_for_send_payload(struct IAPContext* ctx) {
    const size_t header_size = 1 /* sof */ +
                               3 /* long format length */ +
                               1 /* lingo */ +
                               2 /* largest command id */ +
                               2 /* trans id */;
    const size_t footer_size = 1 /* checksum */;

    struct IAPSpan buf = {ctx->send_buf + header_size, SEND_BUFFER_SIZE - header_size - footer_size};
    return buf;
}

int32_t _iap_next_trans_id(struct IAPContext* ctx) {
    if(ctx->trans_id_support == TransIDSupported) {
        return ctx->trans_id += 1;
    } else {
        return -1;
    }
}

IAPBool _iap_send_packet(struct IAPContext* ctx, uint8_t lingo, uint16_t command, int32_t trans_id, uint8_t* final_ptr) {
    uint8_t* ptr          = _iap_get_buffer_for_send_payload(ctx).ptr;
    size_t   payload_size = final_ptr - ptr;

    if(ctx->opts.enable_packet_dump) {
        const IAPBool skip_db_mid =
            lingo == IAPLingoID_ExtendedInterface &&
            command == IAPExtendedInterfaceCommandID_ReturnCategorizedDatabaseRecords &&
            ctx->db_retrieve_remaining > 0 && ctx->db_retrieve_index > 1;
        const IAPBool skip_art_mid =
            ((lingo == IAPLingoID_ExtendedInterface && command == IAPExtendedInterfaceCommandID_RetTrackArtworkData) ||
             (lingo == IAPLingoID_DisplayRemote && command == IAPDisplayRemoteCommandID_RetTrackArtworkData)) &&
            ctx->artwork_chunk_index > 0;
        if(!skip_db_mid && !skip_art_mid) {
            IAP_LOGF("==== dev ====");
            struct IAPSpan payload_span = {
                .ptr  = _iap_get_buffer_for_send_payload(ctx).ptr,
                .size = payload_size,
            };
            _iap_dump_packet(lingo, command, trans_id, payload_span);
        }
    }

#define pack_8(val) \
    ptr -= 1;       \
    *(uint8_t*)ptr = val;
#define pack_16(val) \
    ptr -= 2;        \
    *(uu16*)ptr = swap_16(val);

    /* fill header in reverse order */
    /* trans id */
    if(trans_id >= 0) {
        pack_16(trans_id);
    }
    /* command id */
    if(lingo == IAPLingoID_ExtendedInterface) {
        pack_16(command);
    } else {
        pack_8(command);
    }
    /* lingo */
    pack_8(lingo);
    /* length */
    const uint16_t length = 1 /*lingo*/ + (lingo == IAPLingoID_ExtendedInterface ? 2 : 1) /*command*/ + (trans_id >= 0 ? 2 : 0) + payload_size;
    if(length <= 0xFC) {
        pack_8(length);
    } else {
        pack_16(length);
        pack_8(0);
    }
    /* sof */
    pack_8(IAP_SOF_BYTE);

    /* set checksum */
    uint8_t checksum = 0;
    for(uint8_t* p = ptr + 1 /* exclude sof byte */; p < final_ptr; p += 1) {
        checksum += *p;
    }
    checksum *= -1;
    *final_ptr = checksum;
    iap_platform_log_packet(ctx, iap_false, ptr + 1 /* sof */ + (length <= 0xFC ? 1 : 3), length);

    check_ret(_iap_send_hid_reports(ctx, ptr - ctx->send_buf, final_ptr - ctx->send_buf + 1 /* include checksum */), iap_false);
    return iap_true;
}

static IAPBool push_active_event(struct IAPContext* ctx, struct IAPActiveEvent event) {
    if(!ctx->send_busy) {
        check_ret(event.callback(ctx, &event), iap_false);
        return iap_true;
    }

    for(size_t i = 0; i < array_size(ctx->active_events); i += 1) {
        if(ctx->active_events[i].callback == NULL) {
            ctx->active_events[i] = event;
            return iap_true;
        }
    }
    return iap_false;
}

static IAPBool process_select_sampr(struct IAPContext* ctx, struct IAPActiveEvent* event) {
    if(ctx->waiting_for_audio_attrs_ack) {
        IAP_ERRORF("another sampr request pending");
    }

    struct IAPSpan                            request_span = _iap_get_buffer_for_send_payload(ctx);
    struct IAPTrackNewAudioAttributesPayload* request      = iap_span_alloc(&request_span, sizeof(*request));
    request->sample_rate                                   = swap_32(event->sampr);
    request->sound_check                                   = 0;
    request->volume_adjustment                             = 0;
    const int32_t trans_id                                 = _iap_next_trans_id(ctx);
    check_ret(_iap_send_packet(ctx, IAPLingoID_DigitalAudio, IAPDigitalAudioCommandID_TrackNewAudioAttributes, trans_id, request_span.ptr), iap_false);
    /* waited for only once it is sent, and only a second
     * (iap_periodic_tick()), as no notification goes out meanwhile */
    ctx->waiting_for_audio_attrs_ack = iap_true;
    ctx->audio_attrs_trans_id        = trans_id;
    ctx->audio_attrs_wait_ticks      = 0;
    return iap_true;
}

IAPBool iap_select_sampr(struct IAPContext* ctx, uint32_t sampr) {
    struct IAPActiveEvent event = {
        .callback = process_select_sampr,
        .sampr    = sampr,
    };
    check_ret(push_active_event(ctx, event), iap_false);
    return iap_true;
}

static IAPBool process_control_response(struct IAPContext* ctx, struct IAPActiveEvent* event) {
    struct IAPSpan                          request_span = _iap_get_buffer_for_send_payload(ctx);
    const struct IAPPlatformPendingControl* ctrl         = &event->control_response.control;
    const uint8_t                           status       = event->control_response.result ? IAPAckStatus_Success : IAPAckStatus_ECommandFailed;
    if(ctrl->lingo == IAPLingoID_ExtendedInterface) {
        ipod_ack_ext(ctrl->req_command, status, &request_span);
    } else {
        ipod_ack(ctrl->req_command, status, &request_span, ctrl->ack_command);
    }
    check_ret(_iap_send_packet(ctx, ctrl->lingo, ctrl->ack_command, ctrl->trans_id, request_span.ptr), iap_false);
    return iap_true;
}

IAPBool iap_control_response(struct IAPContext* ctx, struct IAPPlatformPendingControl pending, IAPBool result) {
    struct IAPActiveEvent event = {
        .callback         = process_control_response,
        .control_response = {pending, result},
    };
    if(pending.lingo == IAPLingoID_SimpleRemote && pending.req_command == IAPSimpleRemoteCommandID_ContextButtonStatus) {
        /* no response */
        return iap_true;
    }
    check_ret(push_active_event(ctx, event), iap_false);

    return iap_true;
}
