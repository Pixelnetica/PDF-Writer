/*
   Source File : InputPredictorTIFFSubStream.cpp


   Copyright 2011 Gal Kahana PDFWriter

   Licensed under the Apache License, Version 2.0 (the "License");
   you may not use this file except in compliance with the License.
   You may obtain a copy of the License at

       http://www.apache.org/licenses/LICENSE-2.0

   Unless required by applicable law or agreed to in writing, software
   distributed under the License is distributed on an "AS IS" BASIS,
   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
   See the License for the specific language governing permissions and
   limitations under the License.

   
*/
#include "InputPredictorTIFFSubStream.h"
#include "Trace.h"
#include <stdint.h>

using namespace IOBasicTypes;

InputPredictorTIFFSubStream::InputPredictorTIFFSubStream(void)
{
	mSourceStream = NULL;
	mColors = 0;
	mBitsPerComponent = 0;
	mColumns = 0;
	mRowBuffer = NULL;
	mRowBufferSize = 0;
	mReadColorsCount = 0;
	mReadColors = NULL;
	mReadColorsIndex = NULL;
	mIndexInColor = 0;
	mBitMask = 0;
}

InputPredictorTIFFSubStream::InputPredictorTIFFSubStream(IByteReader* inSourceStream,
														LongBufferSizeType inColors,
														Byte inBitsPerComponent,
														LongBufferSizeType inColumns)
{
	mSourceStream = NULL;
	mRowBuffer = NULL;
	mReadColors = NULL;

	Assign(inSourceStream,inColors,inBitsPerComponent,inColumns);
}

InputPredictorTIFFSubStream::~InputPredictorTIFFSubStream(void)
{
	delete mSourceStream;
	delete[] mRowBuffer;
	delete[] mReadColors;
}

LongBufferSizeType InputPredictorTIFFSubStream::Read(Byte* inBuffer,LongBufferSizeType inBufferSize)
{
	if(!mSourceStream || !mReadColorsIndex || mReadColors == NULL || mRowBuffer == NULL ||
	   mRowBufferSize == 0 || mColors == 0 || mColumns == 0 || mBitsPerComponent == 0)
		return 0;

	LongBufferSizeType readBytes = 0;

	// exhaust what's in the buffer currently
	while(mReadColorsCount > (LongBufferSizeType)(mReadColorsIndex - mReadColors) && readBytes < inBufferSize)
	{
		ReadByteFromColorsArray(inBuffer[readBytes]);
		++readBytes;
	}

	// now repeatedly read bytes from the input stream, and decode
	while(readBytes < inBufferSize && mSourceStream->NotEnded())
	{
		if(mSourceStream->Read(mRowBuffer,mRowBufferSize) != mRowBufferSize)
		{
			TRACE_LOG("InputPredictorTIFFSubStream::Read, problem, expected a full predictor row. didn't make it");
			readBytes = 0;
			break;
		}
		DecodeBufferToColors();

		while(mReadColorsCount > (LongBufferSizeType)(mReadColorsIndex - mReadColors) && readBytes < inBufferSize)
		{
			ReadByteFromColorsArray(inBuffer[readBytes]);
			++readBytes;
		}
	}
	return readBytes;	
}

bool InputPredictorTIFFSubStream::NotEnded()
{
	if(!mSourceStream || !mReadColorsIndex || mReadColors == NULL)
		return false;
	return mSourceStream->NotEnded() || (LongBufferSizeType)(mReadColorsIndex - mReadColors) < mReadColorsCount;
}

void InputPredictorTIFFSubStream::Assign(IByteReader* inSourceStream,
										LongBufferSizeType inColors,
										Byte inBitsPerComponent,
										LongBufferSizeType inColumns)
{
	// Always take ownership of the source stream first
	delete mSourceStream;
	mSourceStream = inSourceStream;

	// Clean up previous buffers
	delete[] mRowBuffer;
	mRowBuffer = NULL;
	mRowBufferSize = 0;
	delete[] mReadColors;
	mReadColors = NULL;
	mReadColorsCount = 0;

	// Reset the remaining state so a rejected parameter set cannot leave Read using
	// values from a previous assignment or an uninitialized construction.
	mColors = 0;
	mBitsPerComponent = 0;
	mColumns = 0;
	mReadColorsIndex = NULL;
	mIndexInColor = 0;
	mBitMask = 0;

	// Validate inputs
	if(inColumns == 0 || inColors == 0 || inBitsPerComponent == 0)
	{
		if(inSourceStream != NULL)
			TRACE_LOG("InputPredictorTIFFSubStream::Assign, invalid zero parameter");
		return;
	}

	// Check multiplication overflow: inColumns * inColors
	if(inColumns > SIZE_MAX / inColors)
	{
		TRACE_LOG("InputPredictorTIFFSubStream::Assign, overflow in columns * colors");
		return;
	}
	LongBufferSizeType colorsTimesColumns = inColumns * inColors;

	// Check next multiplication: colorsTimesColumns * inBitsPerComponent
	if(colorsTimesColumns > SIZE_MAX / inBitsPerComponent)
	{
		TRACE_LOG("InputPredictorTIFFSubStream::Assign, overflow in buffer size calculation");
		return;
	}
	LongBufferSizeType totalBits = colorsTimesColumns * inBitsPerComponent;

	// Check that +7 won't overflow before ceiling division
	if(totalBits > SIZE_MAX - 7)
	{
		TRACE_LOG("InputPredictorTIFFSubStream::Assign, overflow in buffer size rounding");
		return;
	}
	LongBufferSizeType bufferSize = (totalBits + 7) / 8;

	// All validation passed - update remaining member state
	mColors = inColors;
	mBitsPerComponent = inBitsPerComponent;
	mColumns = inColumns;

	mRowBuffer = new Byte[bufferSize];
	mRowBufferSize = bufferSize;

	mReadColorsCount = colorsTimesColumns;
	// only the sub-byte path in DecodeBufferToColors can leave cells unwritten when
	// the defensive bounds check trips. value-initialize in that case so unwritten
	// cells read as 0 instead of uninitialized heap memory. the 8 and >8 bpc paths
	// fully overwrite the buffer and don't need the extra zero pass.
	if(inBitsPerComponent < 8)
		mReadColors = new unsigned short[mReadColorsCount]();
	else
		mReadColors = new unsigned short[mReadColorsCount];
	mReadColorsIndex = mReadColors + mReadColorsCount; // assign to end of array so will know that should read new buffer
	mIndexInColor = 0;

	mBitMask = 0;
	for(Byte i=0;i<inBitsPerComponent;++i)
		mBitMask = (mBitMask<<1) + 1;
}

void InputPredictorTIFFSubStream::ReadByteFromColorsArray(Byte& outBuffer)
{
	if(8 == mBitsPerComponent)
	{
		outBuffer = (Byte)(*mReadColorsIndex);
		++mReadColorsIndex;
	}
	else if(8 > mBitsPerComponent)
	{
		outBuffer = 0;
		const LongBufferSizeType samplesPerByte = 8/mBitsPerComponent;
		for(LongBufferSizeType i=0;i<samplesPerByte;++i)
		{
			outBuffer = (outBuffer<<mBitsPerComponent);
			// the final group may contain fewer samples than a full output byte;
			// leave the missing low-order samples at zero instead of reading past
			// mReadColors. the array is value-initialized, so in-bounds unwritten
			// cells already decode as 0.
			if(mReadColorsIndex < mReadColors + mReadColorsCount)
				outBuffer += (Byte)(*mReadColorsIndex);
			++mReadColorsIndex;
		}
		// keep the cursor inside the array's one-past range; the final group may
		// advance it further even though no further dereference follows.
		if(mReadColorsIndex > mReadColors + mReadColorsCount)
			mReadColorsIndex = mReadColors + mReadColorsCount;
	}
	else // 8 < mBitsPerComponent [which is just 16 for now]
	{
		outBuffer =(Byte)(((*mReadColorsIndex)>>(mBitsPerComponent - (mIndexInColor+1)*8)) & 0xff);
		++mIndexInColor;
		if(mBitsPerComponent/8 == mIndexInColor)
		{
			++mReadColorsIndex;
			mIndexInColor = 0;
		}
	}
}

void InputPredictorTIFFSubStream::DecodeBufferToColors()
{	
	//1. Split to colors. Use array of colors (should be columns * colors). Each time take BitsPerComponent of the buffer
	//2. Once you got the "colors", loop the array, setting values after diffs (use modulo of bit mask for "sign" computing)
	//3. Now you have the colors array. 
	LongBufferSizeType i = 0;

	// read the colors differences according to bits per component
	if(8 == mBitsPerComponent)
	{
		for(; i < mReadColorsCount;++i)
			mReadColors[i] = mRowBuffer[i];
	}
	else if(8 > mBitsPerComponent)
	{
		const LongBufferSizeType samplesPerByte = 8/mBitsPerComponent;
		for(; i < mRowBufferSize;++i)
		{
			for(LongBufferSizeType j=0; j < samplesPerByte; ++j)
			{
				LongBufferSizeType writeIndex = (i+1)*samplesPerByte - j - 1;
				// The final byte may hold fewer samples than a full output byte. Its
				// low-order (right-padded) groups have indices past the sample count;
				// skip those cells and keep decoding the in-bounds high-order groups.
				// Unwritten cells stay zero from the Assign() value-initialization.
				if(writeIndex < mReadColorsCount)
					mReadColors[writeIndex] = mRowBuffer[i] & mBitMask;
				mRowBuffer[i] = mRowBuffer[i]>>mBitsPerComponent;
			}
		}
	}
	else // mBitesPerComponent > 8
	{
		for(; i < mReadColorsCount;++i)
		{
			mReadColors[i] = 0;
			for(Byte j=0;j<mBitsPerComponent/8;++j)
				mReadColors[i] = (mReadColors[i]<<8) + mRowBuffer[i*mBitsPerComponent/8 + j];
		}
	}

	// calculate color values according to diffs
	for(i = mColors; i < mReadColorsCount; ++i)
		mReadColors[i] = (mReadColors[i] + mReadColors[i-mColors]) & mBitMask;

	mReadColorsIndex = mReadColors;
	mIndexInColor = 0;

}