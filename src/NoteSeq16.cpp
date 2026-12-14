#include <string.h>
#include <algorithm>
#include "JWModules.hpp"

#define ROWS 128
#define DEFAULT_ROWS 16
#define COLS 256
#define CELLS (ROWS * COLS)
#define POLY 16
#define HW 11.75 //cell height and width

struct ColNotes {
	int *vals = new int[16];
	bool includeInactive = false;
	bool valid = false;
	int finalHigh = 0;
	int finalLow = 0;

	~ColNotes() {
		delete [] vals;
	}
};

struct NoteSeq16 : Module,QuantizeUtils {
	enum ParamIds {
		LENGTH_KNOB_PARAM,
		PLAY_MODE_KNOB_PARAM,
		CLEAR_BTN_PARAM,
		RND_TRIG_BTN_PARAM,
		RND_AMT_KNOB_PARAM,
		SCALE_KNOB_PARAM,
		NOTE_KNOB_PARAM,
		OCTAVE_KNOB_PARAM,
		LOW_HIGH_SWITCH_PARAM,
		INCLUDE_INACTIVE_PARAM,
		START_PARAM,
		FOLLOW_PLAYHEAD_PARAM,
		NUM_PARAMS
	};
	enum InputIds {
		CLOCK_INPUT,
		RESET_INPUT,
		RND_TRIG_INPUT,
		ROTATE_INPUT,//just keep so we dont mess up param order
		FLIP_INPUT,
		SHIFT_INPUT,
		LENGTH_INPUT,
		START_INPUT,
		SEED_INPUT,
		NUM_INPUTS
	};
	enum OutputIds {
		POLY_VOCT_OUTPUT,
		POLY_GATE_OUTPUT,
		EOC_OUTPUT,
		NUM_OUTPUTS
	};
	enum LightIds {
		NUM_LIGHTS
	};
	enum RndMode {
		RND_BASIC,
		RND_EUCLID,
		RND_SIN_WAVE,
		RND_LIFE_GLIDERS,
		NUM_RND_MODES
	};
	enum ShiftDirection {
		DIR_UP,
		DIR_DOWN
	};
	enum RotateDirection {
		DIR_LEFT,
		DIR_RIGHT
	};
	enum FlipDirection {
		DIR_HORIZ,
		DIR_VERT
	};

	float displayWidth = 0, displayHeight = 0;
	float rate = 1.0 / APP->engine->getSampleRate();
	int seqPos = 0;
	int channels = 1;
	float rndFloat0to1AtClockStep = random::uniform();
	bool goingForward = true;
	bool resetMode = false;
	bool eocOn = false; 
	bool hitEnd = false;
	bool followPlayhead = false;
	bool *cells = new bool[CELLS];
	bool *newCells = new bool[CELLS]{};
	ColNotes *colNotesCache = new ColNotes[COLS];
	ColNotes *colNotesCache2 = new ColNotes[COLS];
	int maxLength = 16; // clamp sequence length to one of {16,32,64,128,256}; default 16 for backwards compatibility
	int rows = DEFAULT_ROWS;
	int randomMinRow = 1;
	int randomMaxRow = DEFAULT_ROWS;
	dsp::SchmittTrigger clockTrig, resetTrig, clearTrig;
	dsp::SchmittTrigger rndTrig, shiftUpTrig, shiftDownTrig;
	dsp::SchmittTrigger flipHorizTrig, flipVertTrig;
	dsp::SchmittTrigger rotateTrig;
	dsp::PulseGenerator gatePulse;

	// Gate pulse length in seconds (for TRIGGER/RETRIGGER modes)
	float gatePulseLenSec = 0.005f;

	enum GateMode { TRIGGER, RETRIGGER, CONTINUOUS };
	GateMode gateMode = TRIGGER;

	NoteSeq16() {
		config(NUM_PARAMS, NUM_INPUTS, NUM_OUTPUTS, NUM_LIGHTS);
		configParam(START_PARAM, 0.0, COLS - 1, 0.0, "Start");
		configParam(LENGTH_KNOB_PARAM, 1.0, COLS, 16.0, "Length");
		configParam<JwPlayModeQuantity>(PLAY_MODE_KNOB_PARAM, 0.0, NUM_PLAY_MODES - 1, 0.0, "Play Mode");
		configParam(CLEAR_BTN_PARAM, 0.0, 1.0, 0.0, "Clear");
		configParam(RND_TRIG_BTN_PARAM, 0.0, 1.0, 0.0, "Random Trigger");
		configParam(RND_AMT_KNOB_PARAM, 0.0, 1.0, 0.1, "Random Amount");
		configParam(INCLUDE_INACTIVE_PARAM, 0.0, 1.0, 0.0, "Drum Mode");
		configParam(OCTAVE_KNOB_PARAM, -5.0, 7.0, 0.0, "Octave");
		configParam(NOTE_KNOB_PARAM, 0.0, QuantizeUtils::NUM_NOTES-1, QuantizeUtils::NOTE_C, "Root Note");
		configParam(SCALE_KNOB_PARAM, 0.0, QuantizeUtils::NUM_SCALES-1, QuantizeUtils::MINOR, "Scale");
		configParam(FOLLOW_PLAYHEAD_PARAM, 0.0, 1.0, 0.0, "Follow Playhead");

		configInput(CLOCK_INPUT, "Clock");
		configInput(RESET_INPUT, "Reset");
		configInput(RND_TRIG_INPUT, "Random Trigger");
		configInput(LENGTH_INPUT, "Length");
		configInput(START_INPUT, "Start");
		configInput(FLIP_INPUT, "Flip");
		configInput(SHIFT_INPUT, "Shift");
		configInput(SEED_INPUT, "Seed input for repeatable randomization");
		configOutput(POLY_VOCT_OUTPUT, "Poly V/Oct");
		configOutput(POLY_GATE_OUTPUT, "Poly Gate");
		configOutput(EOC_OUTPUT, "End of Cycle");

		resetSeq();
		resetMode = true;
		clearCells();

		// Ensure Length knob max reflects current maxLength (default 16)
		if (paramQuantities.size() > LENGTH_KNOB_PARAM && paramQuantities[LENGTH_KNOB_PARAM]) {
			paramQuantities[LENGTH_KNOB_PARAM]->maxValue = maxLength;
			// Clamp initial value into range
			float cur = params[LENGTH_KNOB_PARAM].getValue();
			if (cur > maxLength) params[LENGTH_KNOB_PARAM].setValue((float)maxLength);
		}
	}

	~NoteSeq16() {
		delete [] cells;
		delete [] newCells;
		delete [] colNotesCache;
		delete [] colNotesCache2;
	}

	void onRandomize() override {
		randomizeCells();
	}

	void onReset() override {
		resetSeq();
		resetMode = true;
		clearCells();
	}

	void onSampleRateChange() override {
		rate = 1.0 / APP->engine->getSampleRate();
	}

	json_t *dataToJson() override {
		json_t *rootJ = json_object();
		json_object_set_new(rootJ, "channels", json_integer(channels));
		json_object_set_new(rootJ, "maxLength", json_integer(maxLength));
		json_object_set_new(rootJ, "rows", json_integer(rows));
		json_object_set_new(rootJ, "randomMinRow", json_integer(randomMinRow));
		json_object_set_new(rootJ, "randomMaxRow", json_integer(randomMaxRow));
		json_object_set_new(rootJ, "lengthKnob", json_real(params[LENGTH_KNOB_PARAM].getValue()));
		
		json_t *cellsJ = json_array();
		for (int i = 0; i < rows * COLS; i++) {
			json_t *cellJ = json_integer((int) cells[i]);
			json_array_append_new(cellsJ, cellJ);
		}
		json_object_set_new(rootJ, "cells", cellsJ);
		
		// gateMode
		json_t *gateModeJ = json_integer((int) gateMode);
		json_object_set_new(rootJ, "gateMode", gateModeJ);

		// gate pulse length
		json_object_set_new(rootJ, "gatePulseLenSec", json_real(gatePulseLenSec));

		// follow playhead
		json_object_set_new(rootJ, "followPlayhead", json_boolean(followPlayhead));

		return rootJ;
	}

	void dataFromJson(json_t *rootJ) override {
		json_t *rowsJ = json_object_get(rootJ, "rows");
		int savedRows = json_integer_value(rowsJ);
		rows = (savedRows == 32 || savedRows == 64 || savedRows == 128) ? savedRows : DEFAULT_ROWS;
		json_t *randomMinRowJ = json_object_get(rootJ, "randomMinRow");
		json_t *randomMaxRowJ = json_object_get(rootJ, "randomMaxRow");
		randomMinRow = randomMinRowJ ? clampijw(json_integer_value(randomMinRowJ), 1, rows) : 1;
		randomMaxRow = randomMaxRowJ ? clampijw(json_integer_value(randomMaxRowJ), 1, rows) : rows;

		json_t *channelsJ = json_object_get(rootJ, "channels");
		if (channelsJ){
			channels = json_integer_value(channelsJ);
		} else {
			channels = 4;//hopefully this works for old patches
		}

		// maxLength (optional; defaults to COLS)
		json_t *maxLengthJ = json_object_get(rootJ, "maxLength");
		if (maxLengthJ) {
			int ml = json_integer_value(maxLengthJ);
			// allow only specific supported values; fallback to COLS
			if (ml == 16 || ml == 32 || ml == 64 || ml == 128 || ml == 256) maxLength = ml; else maxLength = 16;
		} else {
			// For old patches without this field, default to 16
			maxLength = 16;
		}

		// Ensure Length knob max tracks loaded maxLength and clamp value
		if (paramQuantities.size() > LENGTH_KNOB_PARAM && paramQuantities[LENGTH_KNOB_PARAM]) {
			paramQuantities[LENGTH_KNOB_PARAM]->maxValue = maxLength;
			float cur = params[LENGTH_KNOB_PARAM].getValue();
			if (cur > maxLength) params[LENGTH_KNOB_PARAM].setValue((float)maxLength);
		}

		// Restore saved length knob after maxLength is applied.
		// This avoids load-order clamping (e.g. saved 32 can get clamped to 16 before maxLength is read).
		json_t *lengthKnobJ = json_object_get(rootJ, "lengthKnob");
		if (lengthKnobJ && (json_is_real(lengthKnobJ) || json_is_integer(lengthKnobJ))) {
			float savedLen = (float) json_number_value(lengthKnobJ);
			savedLen = clampfjw(savedLen, 1.0f, (float)maxLength);
			params[LENGTH_KNOB_PARAM].setValue(savedLen);
		}

		json_t *cellsJ = json_object_get(rootJ, "cells");
		if (cellsJ && json_is_array(cellsJ)) {
			// Clear current grid
			for (int i = 0; i < CELLS; i++) {
				cells[i] = false;
			}
			size_t arrLen = json_array_size(cellsJ);
			if (arrLen == (size_t)(rows * COLS)) {
				// Current format, row-major by COLS stride.
				for (int i = 0; i < rows * COLS; i++) {
					json_t *cellJ = json_array_get(cellsJ, i);
					if (cellJ)
						cells[i] = !!json_integer_value(cellJ);
				}
			}
			else if (arrLen % rows == 0) {
				// Legacy formats with fewer columns, e.g. 16x16. Map row-major (stride = oldCols) into current grid.
				int oldCols = (int)(arrLen / rows);
				oldCols = std::max(0, std::min(oldCols, COLS));
				for (int y = 0; y < rows; y++) {
					for (int x = 0; x < oldCols; x++) {
						int iOld = y * oldCols + x;
						json_t *cellJ = json_array_get(cellsJ, iOld);
						if (!cellJ) continue;
						bool on = !!json_integer_value(cellJ);
						cells[iFromXY(x, y)] = on;
					}
				}
			}
			// else: unknown shape; leave cleared
		}

		// gateMode
		json_t *gateModeJ = json_object_get(rootJ, "gateMode");
		if (gateModeJ)
			gateMode = (GateMode)json_integer_value(gateModeJ);

		// gate pulse length
		json_t *gatePulseLenSecJ = json_object_get(rootJ, "gatePulseLenSec");
		if (gatePulseLenSecJ) {
			gatePulseLenSec = (float) json_number_value(gatePulseLenSecJ);
			gatePulseLenSec = clampfjw(gatePulseLenSec, 0.001f, 10.0f);
		}

		// follow playhead
		json_t *followPlayheadJ = json_object_get(rootJ, "followPlayhead");
		if (followPlayheadJ) {
			followPlayhead = json_boolean_value(followPlayheadJ);
			params[FOLLOW_PLAYHEAD_PARAM].setValue(followPlayhead ? 1.0f : 0.0f);
		}

		gridChanged();
	}

	void process(const ProcessArgs &args) override {
		ScopedLocalRngSeed scopedSeed(inputs[SEED_INPUT].isConnected(), inputs[SEED_INPUT].getVoltage());
		
		// Update follow flag from panel switch each frame
		followPlayhead = params[FOLLOW_PLAYHEAD_PARAM].getValue() > 0.5f;
		if (clearTrig.process(params[CLEAR_BTN_PARAM].getValue())) { clearCells(); }
		if (rndTrig.process(params[RND_TRIG_BTN_PARAM].getValue() + inputs[RND_TRIG_INPUT].getVoltage())) { randomizeCells(); }
		if (flipVertTrig.process(inputs[FLIP_INPUT].getVoltage())) { flipCells(DIR_VERT); }
		if (shiftUpTrig.process(inputs[SHIFT_INPUT].getVoltage())) { shiftCells(DIR_UP); }
		if (rotateTrig.process(inputs[ROTATE_INPUT].getVoltage())) { rotateSquaresAcross(DIR_RIGHT); }

		if (resetTrig.process(inputs[RESET_INPUT].getVoltage())) {
			resetMode = true;
		}

		if (clockTrig.process(inputs[CLOCK_INPUT].getVoltage())) {
			if(resetMode){
				resetMode = false;
				hitEnd = false;
				resetSeqToEnd();
			}
			clockStep();
		}

		bool pulse = gatePulse.process(1.0 / args.sampleRate);
		// ////////////////////////////////////////////// POLY OUTPUTS //////////////////////////////////////////////
		
		int *polyYVals = getYValsFromBottomAtSeqPos(params[INCLUDE_INACTIVE_PARAM].getValue());
		for(int i=0;i<channels;i++){ //param # starts from bottom
			bool hasVal = polyYVals[i] > -1;
			bool cellActive = hasVal && cells[iFromXY(seqPos, rows - polyYVals[i] - 1)];
			if(cellActive){ 
				float volts = closestVoltageForRow(polyYVals[i]);
				outputs[POLY_VOCT_OUTPUT].setVoltage(volts, i);
			}
			bool gateOn = cellActive;
			if (gateMode == TRIGGER) gateOn = gateOn && pulse;
			else if (gateMode == RETRIGGER) gateOn = gateOn && !pulse;
			outputs[POLY_GATE_OUTPUT].setVoltage(gateOn ? 10.0 : 0.0, i);
		}
		outputs[POLY_GATE_OUTPUT].setChannels(channels);
		outputs[POLY_VOCT_OUTPUT].setChannels(channels);
		outputs[EOC_OUTPUT].setVoltage((pulse && eocOn) ? 10.0 : 0.0);
	}

	int * getYValsFromBottomAtSeqPos(bool includeInactive){
		int finalHigh = getFinalHighestNote1to16();
		int finalLow = getFinalLowestNote1to16();
		ColNotes *cache = includeInactive ? colNotesCache : colNotesCache2;
		if(cache[seqPos].valid && cache[seqPos].finalHigh == finalHigh && cache[seqPos].finalLow == finalLow){
			return cache[seqPos].vals;
		}
		
		cache[seqPos].valid = true;
		cache[seqPos].finalHigh = finalHigh;
		cache[seqPos].finalLow = finalLow;
		cache[seqPos].includeInactive = includeInactive;
		for(int i=0;i<POLY;i++){ cache[seqPos].vals[i] = -1; }

		int valIdx = 0;
		for(int y=rows-1; y>=0 && valIdx<POLY; y--){
			if(cells[iFromXY(seqPos, y)] || includeInactive){
				int yFromBottom = rows - 1 - y;
				if(yFromBottom <= finalHigh-1 && yFromBottom >= finalLow-1){
					cache[seqPos].vals[valIdx++] = yFromBottom;
				}
			}
		}
		return cache[seqPos].vals;
	}

	int findYValIdx(int arr[], int valToFind){
		for(int i=0; i < POLY; i++){
			if(arr[i] == valToFind){
				return i;
			}
		}		
		return -1;
	}

	void gridChanged(){
		for(int x=0; x < COLS; x++){
			colNotesCache[x].valid = false;
			colNotesCache2[x].valid = false;
		}
	}

	int getFinalHighestNote1to16(){
		return rows;
	}

	int getFinalLowestNote1to16(){
		return 1;
	}

	float closestVoltageForRow(int cellYFromBottom){
		int octave = params[OCTAVE_KNOB_PARAM].getValue();
		int rootNote = params[NOTE_KNOB_PARAM].getValue();
		int scale = params[SCALE_KNOB_PARAM].getValue();
		return closestVoltageInScaleFromRoot(octave + (cellYFromBottom * 0.0833), rootNote, scale);
	}

	void clockStep(){
		gatePulse.trigger(gatePulseLenSec);
		rndFloat0to1AtClockStep = random::uniform();

		int curPlayMode = getPlayMode();
		int seqLen = getSeqLen();
		int seqStart = getSeqStart();
		int seqEnd = getSeqEnd();
		eocOn = false;

		if(curPlayMode == PM_FWD_LOOP){
			seqPos++;
			if(seqPos > seqEnd){ 
				seqPos = seqStart; 
				if(hitEnd){eocOn = true;}
				hitEnd = true;
			}
			goingForward = true;
		} else if(curPlayMode == PM_BWD_LOOP){
			seqPos = seqPos > seqStart ? seqPos - 1 : seqEnd;
			goingForward = false;
			if(seqPos == seqEnd){
				if(hitEnd){eocOn = true;}
				hitEnd = true;
			}
		} else if(curPlayMode == PM_FWD_BWD_LOOP || curPlayMode == PM_BWD_FWD_LOOP){
			if(goingForward){
				if(seqPos < seqEnd){
					seqPos++;
				} else {
					seqPos--;
					goingForward = false;
					if(hitEnd){eocOn = true;}
					hitEnd = true;
				}
			} else {
				if(seqPos > seqStart){
					seqPos--;
				} else {
					seqPos++;
					goingForward = true;
					if(hitEnd){eocOn = true;}
					hitEnd = true;
				}
			}
		} else if(curPlayMode == PM_RANDOM_POS){
			seqPos = seqStart + int(random::uniform() * seqLen);
		}
		seqPos = clampijw(seqPos, seqStart, seqEnd);
	}

	void resetSeq(){
		int curPlayMode = getPlayMode();
		if(curPlayMode == PM_FWD_LOOP || curPlayMode == PM_FWD_BWD_LOOP || curPlayMode == PM_RANDOM_POS){
			seqPos = getSeqStart();
		} else if(curPlayMode == PM_BWD_LOOP || curPlayMode == PM_BWD_FWD_LOOP){
			seqPos = clampijw(getSeqStart() + getSeqLen(), 0, COLS - 1);
		}
	}

	void resetSeqToEnd(){
		int curPlayMode = getPlayMode();
		if(curPlayMode == PM_FWD_LOOP || curPlayMode == PM_FWD_BWD_LOOP || curPlayMode == PM_RANDOM_POS){
			seqPos = clampijw(getSeqStart() + getSeqLen(), 0, COLS - 1);
		} else if(curPlayMode == PM_BWD_LOOP || curPlayMode == PM_BWD_FWD_LOOP){
			seqPos = getSeqStart();
		}
	}

	int getSeqLen(){
		int ml = clampijw(maxLength, 1, COLS);
		int inputOffset = int(rescalefjw(inputs[LENGTH_INPUT].getVoltage(), 0, 10.0, 0.0, float(ml - 1)));
		int len = clampijw(params[LENGTH_KNOB_PARAM].getValue() + inputOffset, 1.0, float(ml));
		return len;
	}

	int getSeqStart(){
		int inputOffset = int(rescalefjw(inputs[START_INPUT].getVoltage(), 0, 10.0, 0.0, float(COLS - 1)));
		int start = clampijw(params[START_PARAM].getValue() + inputOffset, 0.0, float(COLS - 1));
		return start;
	}

	int getSeqEnd(){
		int seqEnd = clampijw(getSeqStart() + getSeqLen() - 1, 0, COLS - 1);
		return seqEnd;
	}

	int getPlayMode(){
		int mode = clampijw(params[PLAY_MODE_KNOB_PARAM].getValue(), 0.0, NUM_PLAY_MODES - 1);
		return mode;
	}

	void clearCells() {
		for(int i=0;i<CELLS;i++){
			cells[i] = false;
		}
		gridChanged();
	}

	void setRows(int value) {
		if (value != 16 && value != 32 && value != 64 && value != 128) {
			WARN("NoteSeq16: unsupported grid height %d", value);
			return;
		}
		if (value == rows) return;
		std::fill(newCells, newCells + CELLS, false);
		// Anchor notes to the bottom so changing height preserves their pitches.
		for (int y = 0; y < std::min(rows, value); y++) {
			for (int x = 0; x < COLS; x++) {
				newCells[iFromXY(x, value - 1 - y)] = cells[iFromXY(x, rows - 1 - y)];
			}
		}
		randomMaxRow = randomMaxRow == rows ? value : std::min(randomMaxRow, value);
		randomMinRow = std::min(randomMinRow, value);
		rows = value;
		swapCells();
	}

	void repeatFirst16StepsAcross() {
		for (int x = 16; x < COLS; x++) {
			int srcX = x % 16;
			for (int y = 0; y < rows; y++) {
				cells[iFromXY(x, y)] = cells[iFromXY(srcX, y)];
			}
		}
		gridChanged();
	}

	// Rotate each 16x16 square across the active grid (ignore length/start).
	// Direction is clockwise (DIR_RIGHT) or counter-clockwise (DIR_LEFT).
	void rotateSquaresAcross(RotateDirection dir){
		for(int blockY = 0; blockY < rows; blockY += 16){
			for(int blockStart = 0; blockStart < COLS; blockStart += 16){
				for(int y=0; y<16; y++){
					for(int x=0; x<16; x++){
						int newX = dir == DIR_RIGHT ? 15 - y : y;
						int newY = dir == DIR_RIGHT ? x : 15 - x;
						newCells[iFromXY(blockStart + newX, blockY + newY)] =
							cells[iFromXY(blockStart + x, blockY + y)];
					}
				}
			}
		}
		swapCells();
	}

	void flipCells(FlipDirection dir){
		for(int x=0; x < COLS; x++){
			for(int y=0; y < rows; y++){
				switch(dir){
					case DIR_HORIZ:
						newCells[iFromXY(x, y)] = cells[iFromXY(COLS - 1 - x, y)];
						break;
					case DIR_VERT:
						newCells[iFromXY(x, y)] = cells[iFromXY(x, rows - 1 - y)];
						break;
				}

			}
		}
		swapCells();
	}

	void shiftCells(ShiftDirection dir){
		int amount = 1;
		for(int x=0; x < COLS; x++){
			for(int y=0; y < rows; y++){
				int newY = 0;
				switch(dir){
					case DIR_UP:
						//if at top, start from bottom up
						newY = (y + amount) % rows;
						if(newY < 0) newY = rows + newY;
						newCells[iFromXY(x, y)] = cells[iFromXY(x, newY)];
						break;
					case DIR_DOWN:
						//if at bottom, start from top down
						newY = (y - amount) % rows;
						if(newY < 0) newY = rows + newY;
						newCells[iFromXY(x, y)] = cells[iFromXY(x, newY)];
						break;
				}

			}
		}
		swapCells();
	}

	void swapCells() {
		std::swap(cells, newCells);
		gridChanged();

		for(int i=0;i<CELLS;i++){
			newCells[i] = false;
		}
	}
	void randomizeCells() {
		clearCells();
		float rndAmt = params[RND_AMT_KNOB_PARAM].getValue();
		switch(0){
		// switch(int(params[RND_MODE_KNOB_PARAM].getValue())){
			case RND_BASIC:{
				for(int i=0;i<rows * COLS;i++){
					setCellOn(xFromI(i), yFromI(i), random::uniform() < rndAmt);
				}
				break;
			}
			case RND_EUCLID:{
				for(int y=0; y < rows; y++){
					if(random::uniform() < rndAmt){
						int div = int(random::uniform() * COLS * 0.5) + 1;
						for(int x=0; x < COLS; x++){
							setCellOn(x, y, x % div == 0);
						}
					}
				}
				break;
			}
			case RND_SIN_WAVE:{
				int sinCount = int(rndAmt * 3) + 1;
				for(int i=0;i<sinCount;i++){
					float angle = 0;
					float angleInc = random::uniform();
					float offset = rows * 0.5;
					for(int x=0;x<COLS;x+=1){
						int y = int(offset + (sinf(angle)*(offset)));
						setCellOn(x, y, true);
						angle+=angleInc;
					}
				}
				break;
			}
			case RND_LIFE_GLIDERS:{
				int gliderCount = int(rndAmt * 20);
				int size = 3;
				for(int i=0;i<gliderCount;i++){
					int x = size + int(random::uniform() * (COLS-size*2));
					int y = size + int(random::uniform() * (rows-size*2));
					if(random::uniform() < 0.5){
						//down
						if(random::uniform() < 0.5){
							//right
							setCellOn(x, y, true);
							setCellOn(x+1, y+1, true);
							setCellOn(x+1, y+2, true);
							setCellOn(x, y+2, true);
							setCellOn(x-1, y+2, true);
						} else {
							//left
							setCellOn(x, y, true);
							setCellOn(x-1, y+1, true);
							setCellOn(x+1, y+2, true);
							setCellOn(x, y+2, true);
							setCellOn(x-1, y+2, true);
						}
					} else {
						//up
						if(random::uniform() < 0.5){
							//right
							setCellOn(x, y, true);
							setCellOn(x+1, y-1, true);
							setCellOn(x+1, y-2, true);
							setCellOn(x, y-2, true);
							setCellOn(x-1, y-2, true);
						} else {
							//left
							setCellOn(x, y, true);
							setCellOn(x-1, y-1, true);
							setCellOn(x+1, y-2, true);
							setCellOn(x, y-2, true);
							setCellOn(x-1, y-2, true);
						}
					}
				}
				break;
			}
		}
		// Keep the random stream unchanged for seeded patches, then restrict the generated grid.
		for (int y = 0; y < rows; y++) {
			int rowFromBottom = rows - y;
			if (rowFromBottom < randomMinRow || rowFromBottom > randomMaxRow)
				std::fill(cells + y * COLS, cells + (y + 1) * COLS, false);
		}
	}
  
	void setCellOnByDisplayPos(float displayX, float displayY, bool on){
		setCellOn(int(displayX / HW), int(displayY / HW), on);
	}

	void setCellOn(int cellX, int cellY, bool on){
		if(cellX >= 0 && cellX < COLS && 
		   cellY >=0 && cellY < rows){
			cells[iFromXY(cellX, cellY)] = on;
			colNotesCache[cellX].valid = false;
			colNotesCache2[cellX].valid = false;
		}
	}

	bool isCellOnByDisplayPos(float displayX, float displayY){
		return isCellOn(int(displayX / HW), int(displayY / HW));
	}

	bool isCellOn(int cellX, int cellY){
		return cellX >= 0 && cellX < COLS && cellY >= 0 && cellY < rows
			&& cells[iFromXY(cellX, cellY)];
	}

	int iFromXY(int cellX, int cellY){
		return cellX + cellY * COLS;
	}

	int xFromI(int cellI){
		return cellI % COLS;
	}

	int yFromI(int cellI){
		return cellI / COLS;
	}
};

struct NoteSeq16Display : LightWidget {
	NoteSeq16 *module = nullptr;
	bool currentlyTurningOn = false;
	Vec dragPos;
	float scrollX = 0.0f;
	float scrollY = 0.0f;
	int displayedRows = DEFAULT_ROWS;
	bool hovered = false;
	bool scrollDragging = false;
	bool verticalScrollDragging = false;
	bool cellDragging = false;
	float dragThumbOffset = 0.0f;
	NoteSeq16Display(){}

	int getRows() {
		return module ? module->rows : DEFAULT_ROWS;
	}

	Vec gridSize() {
		return Vec(box.size.x - (getRows() > DEFAULT_ROWS ? 6.0f : 0.0f), DEFAULT_ROWS * HW);
	}

	Vec maxScroll() {
		Vec size = gridSize();
		return Vec(std::max(0.0f, float(COLS * HW) - size.x),
			std::max(0.0f, float(getRows() * HW) - size.y));
	}

	Vec thumbSize() {
		Vec size = gridSize();
		return Vec(std::max(20.0f, size.x * size.x / float(COLS * HW)),
			std::max(20.0f, size.y * size.y / float(getRows() * HW)));
	}

	void step() override {
		int rows = getRows();
		if (rows != displayedRows) {
			scrollY += (rows - displayedRows) * HW;
			displayedRows = rows;
		}
		Vec max = maxScroll();
		scrollX = clampfjw(scrollX, 0.0f, max.x);
		scrollY = clampfjw(scrollY, 0.0f, max.y);
		LightWidget::step();
	}

	void paintCell(Vec pos) {
		Vec size = gridSize();
		if (module && pos.x >= 0 && pos.x < size.x && pos.y >= 0 && pos.y < size.y)
			module->setCellOnByDisplayPos(pos.x + scrollX, pos.y + scrollY, currentlyTurningOn);
	}

	void onButton(const event::Button &e) override {
		if (!module) return;
		if (e.action == GLFW_PRESS && e.button == GLFW_MOUSE_BUTTON_LEFT) {
			e.consume(this);
			dragPos = e.pos;
			Vec size = gridSize();
			Vec thumb = thumbSize();
			Vec max = maxScroll();
			if (e.pos.y >= box.size.y - 6.0f && e.pos.x < size.x) {
				scrollDragging = true;
				float thumbX = (size.x - thumb.x) * scrollX / max.x;
				dragThumbOffset = (e.pos.x >= thumbX && e.pos.x <= thumbX + thumb.x)
					? e.pos.x - thumbX : thumb.x * 0.5f;
				updateScrollDrag();
			} else if (getRows() > DEFAULT_ROWS && e.pos.x >= size.x && e.pos.y < size.y) {
				verticalScrollDragging = true;
				float thumbY = (size.y - thumb.y) * scrollY / max.y;
				dragThumbOffset = (e.pos.y >= thumbY && e.pos.y <= thumbY + thumb.y)
					? e.pos.y - thumbY : thumb.y * 0.5f;
				updateScrollDrag();
			} else if (e.pos.x < size.x && e.pos.y < size.y) {
				cellDragging = true;
				currentlyTurningOn = !module->isCellOnByDisplayPos(e.pos.x + scrollX, e.pos.y + scrollY);
				paintCell(e.pos);
			}
		}
	}
	
	void onDragStart(const event::DragStart &e) override {
	}

	void updateScrollDrag() {
		Vec size = gridSize();
		Vec thumb = thumbSize();
		Vec max = maxScroll();
		if (scrollDragging) {
			float track = size.x - thumb.x;
			scrollX = track > 0.0f ? max.x * clampfjw((dragPos.x - dragThumbOffset) / track, 0.0f, 1.0f) : 0.0f;
		} else if (verticalScrollDragging) {
			float track = size.y - thumb.y;
			scrollY = track > 0.0f ? max.y * clampfjw((dragPos.y - dragThumbOffset) / track, 0.0f, 1.0f) : 0.0f;
		}
	}

	void onDragMove(const event::DragMove &e) override {
		dragPos = dragPos.plus(e.mouseDelta.div(getAbsoluteZoom()));
		if (scrollDragging || verticalScrollDragging) {
			updateScrollDrag();
		} else if (cellDragging) {
			paintCell(dragPos);
		}
	}

	void onDragEnd(const event::DragEnd &e) override {
		scrollDragging = false;
		verticalScrollDragging = false;
		cellDragging = false;
		LightWidget::onDragEnd(e);
	}

	void onEnter(const event::Enter &e) override {
		hovered = true;
		LightWidget::onEnter(e);
	}

	void onLeave(const event::Leave &e) override {
		hovered = false;
		LightWidget::onLeave(e);
	}

	void onHoverScroll(const event::HoverScroll &e) override {
		Vec max = maxScroll();
		bool shift = APP->window && (APP->window->getMods() & GLFW_MOD_SHIFT);
		if (getRows() == DEFAULT_ROWS || shift) {
			float dx = e.scrollDelta.x != 0.0f ? e.scrollDelta.x : -e.scrollDelta.y;
			scrollX = clampfjw(scrollX + dx * 10.0f, 0.0f, max.x);
		} else {
			scrollX = clampfjw(scrollX + e.scrollDelta.x * 10.0f, 0.0f, max.x);
			scrollY = clampfjw(scrollY - e.scrollDelta.y * 10.0f, 0.0f, max.y);
		}
		e.consume(this);
	}

	void drawLayer(const DrawArgs &args, int layer) override {
		// Clip to viewport
		nvgSave(args.vg);
		nvgScissor(args.vg, 0, 0, box.size.x, box.size.y);

		// background
		nvgFillColor(args.vg, nvgRGB(0, 0, 0));
		nvgBeginPath(args.vg);
		nvgRect(args.vg, 0, 0, box.size.x, box.size.y);
		nvgFill(args.vg);

		if(layer == 1){
			int rows = getRows();
			Vec size = gridSize();
			nvgScissor(args.vg, 0, 0, size.x, size.y);
			//highlight white keys
			int rootNote = module == NULL ? 0 : module->params[NoteSeq16::NOTE_KNOB_PARAM].getValue();
			for(int i=0;i<rows;i++){
				if(!isBlackKey((rows-1-i+rootNote) % 12)){
					nvgFillColor(args.vg, nvgRGB(40, 40, 40));
					nvgBeginPath(args.vg);
					nvgRect(args.vg, 0, i*HW - scrollY, size.x, HW);
					nvgFill(args.vg);
				}
			}

			// auto-follow playhead: smoothly center within viewport to avoid jumping
			if (module && module->followPlayhead) {
				float posX = (module->resetMode ? module->getSeqStart() : module->seqPos) * HW;
				float viewportW = size.x;
				float contentW = COLS * HW;
				float maxScroll = std::max(0.0f, contentW - viewportW);
				float target = posX - viewportW * 0.5f;
				float desired = clampfjw(target, 0.0f, maxScroll);
				// Smoothly approach desired center; small deadzone to reduce micro-movement
				float deadzone = HW * 0.5f;
				if (std::fabs((scrollX + viewportW * 0.5f) - posX) > deadzone) {
					float alpha = 0.2f; // follow smoothing factor
					scrollX = scrollX + (desired - scrollX) * alpha;
				}
			}

			// translate and draw the scrolling grid content
			nvgSave(args.vg);
			nvgTranslate(args.vg, -scrollX, -scrollY);

			float gridH = rows * HW;
			//grid
			nvgStrokeColor(args.vg, nvgRGB(60, 70, 73));
			for(int i=0;i<COLS+1;i++){
				nvgStrokeWidth(args.vg, (i % 4 == 0) ? 2 : 1);
				nvgBeginPath(args.vg);
				nvgMoveTo(args.vg, i * HW, 0);
				nvgLineTo(args.vg, i * HW, gridH);
				nvgStroke(args.vg);
			}
			for(int i=0;i<rows+1;i++){
				// nvgStrokeWidth(args.vg, (i % 4 == 0) ? 2 : 1);
				nvgStrokeWidth(args.vg, 1);
				nvgBeginPath(args.vg);
				nvgMoveTo(args.vg, 0, i * HW);
				nvgLineTo(args.vg, COLS * HW, i * HW);
				nvgStroke(args.vg);
			}

			// blue division lines every 16 columns for visual grouping
			nvgStrokeColor(args.vg, nvgRGB(25, 150, 252));
			nvgStrokeWidth(args.vg, 2);
			for (int i = 0; i <= COLS; i += 16) {
				nvgBeginPath(args.vg);
				nvgMoveTo(args.vg, i * HW, 0);
				nvgLineTo(args.vg, i * HW, gridH);
				nvgStroke(args.vg);
			}

			if(module){
				//cells
				nvgFillColor(args.vg, nvgRGB(255, 151, 9));//orange
				for(int i=0;i<rows * COLS;i++){
					if(module->cells[i]){
						int x = module->xFromI(i);
						int y = module->yFromI(i);
						nvgBeginPath(args.vg);
						nvgRect(args.vg, x * HW, y * HW, HW, HW);
						nvgFill(args.vg);
					}
				}

				nvgStrokeWidth(args.vg, 2);

				//seq start line
				float startX = module->getSeqStart() * HW;
				nvgStrokeColor(args.vg, nvgRGB(25, 150, 252));//blue
				nvgBeginPath(args.vg);
				nvgMoveTo(args.vg, startX, 0);
				nvgLineTo(args.vg, startX, gridH);
				nvgStroke(args.vg);

				//seq length line
				float endX = (module->getSeqEnd() + 1) * HW;
				nvgStrokeColor(args.vg, nvgRGB(255, 243, 9));//yellow
				nvgBeginPath(args.vg);
				nvgMoveTo(args.vg, endX, 0);
				nvgLineTo(args.vg, endX, gridH);
				nvgStroke(args.vg);

				//seq pos
				int pos = module->resetMode ? module->getSeqStart() : module->seqPos;
				nvgStrokeColor(args.vg, nvgRGB(255, 255, 255));
				nvgBeginPath(args.vg);
				nvgRect(args.vg, pos * HW, 0, HW, gridH);
				nvgStroke(args.vg);
			}

			// restore transform so overlay scrollbar stays fixed
			nvgRestore(args.vg);
			nvgScissor(args.vg, 0, 0, box.size.x, box.size.y);

			// Draw overlay scrollbar at bottom
			float trackH = 6.0f;
			float sbTop = box.size.y - trackH;
			nvgBeginPath(args.vg);
			nvgRect(args.vg, 0, sbTop, size.x, trackH);
			NVGcolor trackColor = hovered ? nvgRGB(35, 35, 35) : nvgRGB(25, 25, 25);
			nvgFillColor(args.vg, trackColor);
			nvgFill(args.vg);

			Vec thumb = thumbSize();
			Vec max = maxScroll();
			float thumbX = (size.x - thumb.x) * scrollX / max.x;

			nvgBeginPath(args.vg);
			nvgRect(args.vg, thumbX, sbTop, thumb.x, trackH);
			NVGcolor thumbColor = nvgRGB(255, 255, 255);
			nvgFillColor(args.vg, thumbColor);
			nvgFill(args.vg);
			if (rows > DEFAULT_ROWS) {
				nvgBeginPath(args.vg);
				nvgRect(args.vg, size.x, 0, 6.0f, size.y);
				nvgFillColor(args.vg, trackColor);
				nvgFill(args.vg);
				float thumbY = (size.y - thumb.y) * scrollY / max.y;
				nvgBeginPath(args.vg);
				nvgRect(args.vg, size.x, thumbY, 6.0f, thumb.y);
				nvgFillColor(args.vg, thumbColor);
				nvgFill(args.vg);
			}
		}
		Widget::drawLayer(args, layer);
		nvgResetScissor(args.vg);
		nvgRestore(args.vg);
	}
};

// Simple horizontal scrollbar to control NoteSeq16Display::scrollX
struct NS16HScrollBar : Widget {
	NoteSeq16Display* target = nullptr;
	float contentW = 0.0f;
	float dragX = 0.0f;
	NS16HScrollBar(){}

	void step() override {
		Widget::step();
		if (!target) return;
		contentW = COLS * HW;
	}

	void draw(const DrawArgs &args) override {
		if (!target) return;
		float viewportW = target->box.size.x;
		float trackH = 6.0f;
		// Track
		nvgBeginPath(args.vg);
		nvgRect(args.vg, 0, 0, box.size.x, trackH);
		// Dim when not hovered
		NVGcolor trackColor = target->hovered ? nvgRGB(35, 35, 35) : nvgRGB(25, 25, 25);
		nvgFillColor(args.vg, trackColor);
		nvgFill(args.vg);

		// Thumb size proportional to viewport/content
		float ratio = viewportW / std::max(viewportW, contentW);
		float thumbW = std::max(20.0f, box.size.x * ratio);
		float maxScroll = std::max(0.0f, contentW - viewportW);
		float t = (maxScroll <= 0.0f) ? 0.0f : (target->scrollX / maxScroll);
		float thumbX = (box.size.x - thumbW) * clampfjw(t, 0.0f, 1.0f);

		nvgBeginPath(args.vg);
		nvgRect(args.vg, thumbX, 0, thumbW, trackH);
		NVGcolor thumbColor = target->hovered ? nvgRGB(90, 90, 90) : nvgRGB(70, 70, 70);
		nvgFillColor(args.vg, thumbColor);
		nvgFill(args.vg);
	}

	void onButton(const event::Button &e) override {
		if (!target) return;
		if (e.action == GLFW_PRESS && e.button == GLFW_MOUSE_BUTTON_LEFT) {
			e.consume(this);
			dragX = e.pos.x;
			dragHandle(dragX);
		}
	}

	void onDragMove(const event::DragMove &e) override {
		if (!target) return;
		dragX = clampfjw(dragX + e.mouseDelta.x / getAbsoluteZoom(), 0.0f, box.size.x);
		dragHandle(dragX);
	}

	void dragHandle(float x) {
		float viewportW = target->box.size.x;
		float ratio = viewportW / std::max(viewportW, contentW);
		float thumbW = std::max(20.0f, box.size.x * ratio);
		float clampedX = clampfjw(x - thumbW * 0.5f, 0.0f, box.size.x - thumbW);
		float t = (box.size.x - thumbW) <= 0.0f ? 0.0f : (clampedX / (box.size.x - thumbW));
		float maxScroll = std::max(0.0f, contentW - viewportW);
		target->scrollX = maxScroll * t;
	}
};

struct RndModeKnob : JwSmallSnapKnob {
	RndModeKnob(){}
	std::string formatCurrentValue() override {
		if(getParamQuantity() != NULL){
			switch(int(getParamQuantity()->getDisplayValue())){
				case NoteSeq16::RND_BASIC:return "Basic";
				case NoteSeq16::RND_EUCLID:return "Euclid";
				case NoteSeq16::RND_SIN_WAVE:return "Sine";
				case NoteSeq16::RND_LIFE_GLIDERS:return "Gliders";
			}
		}
		return "";
	}
};

struct NoteSeq16Widget : ModuleWidget { 
	NoteSeq16Widget(NoteSeq16 *module); 
	void appendContextMenu(Menu *menu) override;
};

struct NS16ChannelValueItem : MenuItem {
	NoteSeq16 *module;
	int channels;
	void onAction(const event::Action &e) override {
		module->channels = channels;
	}
};

struct NS16ChannelItem : MenuItem {
	NoteSeq16 *module;
	Menu *createChildMenu() override {
		Menu *menu = new Menu;
		for (int channels = 1; channels <= 16; channels++) {
			NS16ChannelValueItem *item = new NS16ChannelValueItem;
			if (channels == 1)
				item->text = "Monophonic";
			else
				item->text = string::f("%d", channels);
			item->rightText = CHECKMARK(module->channels == channels);
			item->module = module;
			item->channels = channels;
			menu->addChild(item);
		}
		return menu;
	}
};


NoteSeq16Widget::NoteSeq16Widget(NoteSeq16 *module) {
	setModule(module);
	box.size = Vec(RACK_GRID_WIDTH*13, RACK_GRID_HEIGHT);

	setPanel(createPanel(
		asset::plugin(pluginInstance, "res/NoteSeq16.svg"), 
		asset::plugin(pluginInstance, "res/NoteSeq16.svg")
	));

	// Inline viewport with internal clipping and horizontal scroll
	NoteSeq16Display *display = new NoteSeq16Display();
	display->module = module;
	display->box.pos = Vec(3, 75);
	// Reserve extra vertical space at bottom for the scrollbar so it doesn't cover the bottom row
	display->box.size = Vec(188, 196);
	addChild(display);
	if(module != NULL){
		module->displayWidth = display->box.size.x;
		module->displayHeight = display->box.size.y;
	}

	// Built-in overlay scrollbar is drawn and handled inside NoteSeq16Display

	addChild(createWidget<Screw_J>(Vec(16, 2)));
	addChild(createWidget<Screw_J>(Vec(16, 365)));
	addChild(createWidget<Screw_W>(Vec(box.size.x-29, 2)));
	addChild(createWidget<Screw_W>(Vec(box.size.x-29, 365)));

	///////////////////////////////////////////////////// LEFT SIDE /////////////////////////////////////////////////////

	//row 1
	addInput(createInput<TinyPJ301MPort>(Vec(7.5, 40), module, NoteSeq16::CLOCK_INPUT));
	addInput(createInput<TinyPJ301MPort>(Vec(33, 40), module, NoteSeq16::RESET_INPUT));

	addInput(createInput<TinyPJ301MPort>(Vec(58, 40), module, NoteSeq16::START_INPUT));
	addParam(createParam<JwSmallSnapKnob>(Vec(75, 35), module, NoteSeq16::START_PARAM));
	addInput(createInput<TinyPJ301MPort>(Vec(108, 40), module, NoteSeq16::LENGTH_INPUT));
	addParam(createParam<JwSmallSnapKnob>(Vec(125, 35), module, NoteSeq16::LENGTH_KNOB_PARAM));
	
	JwPlayModeKnob *playModeKnob = dynamic_cast<JwPlayModeKnob*>(createParam<JwPlayModeKnob>(Vec(158, 35), module, NoteSeq16::PLAY_MODE_KNOB_PARAM));
	CenteredLabel* const playModeLabel = new CenteredLabel;
	playModeLabel->box.pos = Vec(85.5, 35);
	playModeLabel->text = "";
	playModeKnob->connectLabel(playModeLabel, module);
	addChild(playModeLabel);
	addParam(playModeKnob);

	//row 3
	addParam(createParam<TinyButton>(Vec(25, 273), module, NoteSeq16::CLEAR_BTN_PARAM));
	addInput(createInput<TinyPJ301MPort>(Vec(25, 291), module, NoteSeq16::RND_TRIG_INPUT));
	addParam(createParam<TinyButton>(Vec(45, 291), module, NoteSeq16::RND_TRIG_BTN_PARAM));
	addParam(createParam<JwTinyKnob>(Vec(65, 291), module, NoteSeq16::RND_AMT_KNOB_PARAM));
	addInput(createInput<TinyPJ301MPort>(Vec(25, 310), module, NoteSeq16::SEED_INPUT));

	float bottomInpY = 338;
	addInput(createInput<TinyPJ301MPort>(Vec(37, bottomInpY), module, NoteSeq16::ROTATE_INPUT));
	addInput(createInput<TinyPJ301MPort>(Vec(68, bottomInpY), module, NoteSeq16::FLIP_INPUT));
	addInput(createInput<TinyPJ301MPort>(Vec(96, bottomInpY), module, NoteSeq16::SHIFT_INPUT));

	///////////////////////////////////////////////////// RIGHT SIDE /////////////////////////////////////////////////////

	addOutput(createOutput<Blue_TinyPJ301MPort>(Vec(139, bottomInpY), module, NoteSeq16::POLY_VOCT_OUTPUT));
	addOutput(createOutput<Blue_TinyPJ301MPort>(Vec(171, bottomInpY), module, NoteSeq16::POLY_GATE_OUTPUT));
	addParam(createParam<JwHorizontalSwitch>(Vec(80, 361), module, NoteSeq16::INCLUDE_INACTIVE_PARAM));
	// Follow Playhead switch
	addParam(createParam<JwHorizontalSwitch>(Vec(63, 273), module, NoteSeq16::FOLLOW_PLAYHEAD_PARAM));
	addOutput(createOutput<TinyPJ301MPort>(Vec(139, 361), module, NoteSeq16::EOC_OUTPUT));

	///// NOTE AND SCALE CONTROLS /////
	float pitchParamYVal = 282;
	float labelY = 160;

	NoteKnob *noteKnob = dynamic_cast<NoteKnob*>(createParam<NoteKnob>(Vec(95, pitchParamYVal), module, NoteSeq16::NOTE_KNOB_PARAM));
	CenteredLabel* const noteLabel = new CenteredLabel;
	noteLabel->box.pos = Vec(53, labelY);
	noteLabel->text = "";
	noteKnob->connectLabel(noteLabel, module);
	addChild(noteLabel);
	addParam(noteKnob);

	addParam(createParam<JwSmallSnapKnob>(Vec(127, pitchParamYVal), module, NoteSeq16::OCTAVE_KNOB_PARAM));

	ScaleKnob *scaleKnob = dynamic_cast<ScaleKnob*>(createParam<ScaleKnob>(Vec(158, pitchParamYVal), module, NoteSeq16::SCALE_KNOB_PARAM));
	CenteredLabel* const scaleLabel = new CenteredLabel;
	scaleLabel->box.pos = Vec(84, labelY);
	scaleLabel->text = "";
	scaleKnob->connectLabel(scaleLabel, module);
	addChild(scaleLabel);
	addParam(scaleKnob);
}

struct NoteSeq16GateModeItem : MenuItem {
	NoteSeq16 *noteSeq16;
	NoteSeq16::GateMode gateMode;
	void onAction(const event::Action &e) override {
		noteSeq16->gateMode = gateMode;
	}
	void step() override {
		rightText = (noteSeq16->gateMode == gateMode) ? "✔" : "";
		MenuItem::step();
	}
};

struct NS16RandomRowQuantity : Quantity {
	NoteSeq16 *module;
	bool minimum;
	float value;

	NS16RandomRowQuantity(NoteSeq16 *module, bool minimum)
		: module(module), minimum(minimum), value(minimum ? module->randomMinRow : module->randomMaxRow) {}

	void setValue(float value) override {
		// Keep fractional drag movement; only the module's row index is rounded.
		this->value = clampfjw(value, getMinValue(), getMaxValue());
		int row = (int)std::round(this->value);
		if (minimum)
			module->randomMinRow = row;
		else
			module->randomMaxRow = row;
	}
	float getValue() override { return value; }
	float getMinValue() override { return 1; }
	float getMaxValue() override { return module->rows; }
	float getDefaultValue() override { return minimum ? 1 : module->rows; }
	int getDisplayPrecision() override { return 0; }
	std::string getDisplayValueString() override { return string::f("%d", (int)std::round(getValue())); }
	std::string getLabel() override { return minimum ? "Random minimum row" : "Random maximum row"; }
};

struct NS16RandomRowSlider : ui::Slider {
	NS16RandomRowSlider(NoteSeq16 *module, bool minimum) {
		quantity = new NS16RandomRowQuantity(module, minimum);
		box.size.x = 200.f;
	}
	~NS16RandomRowSlider() { delete quantity; }
};

void NoteSeq16Widget::appendContextMenu(Menu *menu) {
	NoteSeq16 *noteSeq16 = dynamic_cast<NoteSeq16*>(module);
	menu->addChild(new MenuSeparator());

	NS16ChannelItem *channelItem = new NS16ChannelItem;
	channelItem->text = "Polyphony channels";
	channelItem->rightText = string::f("%d", noteSeq16->channels) + " " +RIGHT_ARROW;
	channelItem->module = noteSeq16;
	menu->addChild(channelItem);
	
	// Max length submenu
	struct NS16MaxLenValueItem : MenuItem {
		NoteSeq16 *module;
		int value;
		void onAction(const event::Action &e) override {
			int oldMax = std::max(1, module->maxLength);
			float cur = module->params[NoteSeq16::LENGTH_KNOB_PARAM].getValue();
			float norm = (oldMax > 1) ? (cur - 1.0f) / float(oldMax - 1) : 0.0f;
			norm = clampfjw(norm, 0.0f, 1.0f);

			module->maxLength = value;
			// Update length knob max and clamp current value within new max
			if (module->paramQuantities.size() > NoteSeq16::LENGTH_KNOB_PARAM && module->paramQuantities[NoteSeq16::LENGTH_KNOB_PARAM]) {
				module->paramQuantities[NoteSeq16::LENGTH_KNOB_PARAM]->maxValue = (float)value;
			}

			float remapped = 1.0f + norm * float(value - 1);
			module->params[NoteSeq16::LENGTH_KNOB_PARAM].setValue(clampfjw(remapped, 1.0f, float(value)));
		}
		void step() override {
			rightText = CHECKMARK(module->maxLength == value);
			MenuItem::step();
		}
	};
	struct NS16MaxLenItem : MenuItem {
		NoteSeq16 *module;
		Menu *createChildMenu() override {
			Menu *menu = new Menu;
			int options[4] = {16, 32, 64, 128};
			for (int i = 0; i < 4; i++) {
				NS16MaxLenValueItem *item = new NS16MaxLenValueItem;
				item->module = module;
				item->value = options[i];
				item->text = string::f("%d", options[i]);
				menu->addChild(item);
			}
			return menu;
		}
	};
	NS16MaxLenItem *maxLenItem = new NS16MaxLenItem;
	maxLenItem->module = noteSeq16;
	maxLenItem->text = "Max length";
	maxLenItem->rightText = string::f("%d %s", noteSeq16->maxLength, RIGHT_ARROW);
	menu->addChild(maxLenItem);

	menu->addChild(createSubmenuItem("Grid height", string::f("%d", noteSeq16->rows),
		[noteSeq16](Menu *heightMenu) {
			for (int rows : {16, 32, 64, 128}) {
				heightMenu->addChild(createCheckMenuItem(string::f("%d rows", rows), "",
					[noteSeq16, rows]() { return noteSeq16->rows == rows; },
					[noteSeq16, rows]() { noteSeq16->setRows(rows); }));
			}
		}));

	menu->addChild(createMenuLabel("Randomization rows (1 = bottom)"));
	menu->addChild(new NS16RandomRowSlider(noteSeq16, true));
	menu->addChild(new NS16RandomRowSlider(noteSeq16, false));

	struct NS16Repeat16StepsItem : MenuItem {
		NoteSeq16 *module;
		void onAction(const event::Action &e) override {
			module->repeatFirst16StepsAcross();
		}
	};
	NS16Repeat16StepsItem *repeat16Item = new NS16Repeat16StepsItem;
	repeat16Item->module = noteSeq16;
	repeat16Item->text = "Repeat 16 Steps";
	menu->addChild(repeat16Item);

	// Follow Playhead is controlled from the panel

	MenuLabel *modeLabel = new MenuLabel();
	modeLabel->text = "Gate Mode";
	menu->addChild(modeLabel);

	NoteSeq16GateModeItem *triggerItem = new NoteSeq16GateModeItem();
	triggerItem->text = "Trigger";
	triggerItem->noteSeq16 = noteSeq16;
	triggerItem->gateMode = NoteSeq16::TRIGGER;
	menu->addChild(triggerItem);

	NoteSeq16GateModeItem *retriggerItem = new NoteSeq16GateModeItem();
	retriggerItem->text = "Retrigger";
	retriggerItem->noteSeq16 = noteSeq16;
	retriggerItem->gateMode = NoteSeq16::RETRIGGER;
	menu->addChild(retriggerItem);

	NoteSeq16GateModeItem *continuousItem = new NoteSeq16GateModeItem();
	continuousItem->text = "Continuous";
	continuousItem->noteSeq16 = noteSeq16;
	continuousItem->gateMode = NoteSeq16::CONTINUOUS;
	menu->addChild(continuousItem);

	MenuLabel *gatePulseLabel = new MenuLabel();
	gatePulseLabel->text = "Gate Length";
	menu->addChild(gatePulseLabel);

	GatePulseMsSlider* gateSlider = new GatePulseMsSlider();
	{
		auto qp = static_cast<GatePulseMsQuantity*>(gateSlider->quantity);
		qp->getSeconds = [noteSeq16](){ return noteSeq16->gatePulseLenSec; };
		qp->setSeconds = [noteSeq16](float v){ noteSeq16->gatePulseLenSec = v; };
		qp->defaultSeconds = 0.1f;
		qp->label = "Gate Length";
	}
	gateSlider->box.size.x = 175.0f;
	menu->addChild(gateSlider);
}


Model *modelNoteSeq16 = createModel<NoteSeq16, NoteSeq16Widget>("NoteSeq16");
