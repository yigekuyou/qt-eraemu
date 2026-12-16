// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QtQml/qqmlregistration.h>
#include "GameData/game_base_data.h"
#include "GameData/Variable/variable_storage.h"
#include "GameView/audio_pipeline_pool.h"

struct GameBaseDataRegistration {
	Q_GADGET
	QML_FOREIGN(GameBaseData)
	QML_NAMED_ELEMENT(GameBaseData)
};

struct VariableStorageRegistration {
	Q_GADGET
	QML_FOREIGN(VariableStorage)
	QML_NAMED_ELEMENT(VariableStorage)
};

struct AudioPipelinePoolRegistration {
	Q_GADGET
	QML_FOREIGN(AudioPipelinePool)
	QML_NAMED_ELEMENT(AudioPipelinePool)
};
