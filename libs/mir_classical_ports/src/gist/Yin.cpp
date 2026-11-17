// SPDX-License-Identifier: GPL-3.0-or-later
// Local source port of Gist @ d6a921b3cd3a642123767a7c27699ac160fe8fd1.
//=======================================================================
/** @file Yin.cpp
 *  @brief Implementation of the YIN pitch detection algorithm (de Cheveigné and Kawahara)
 *  @author Adam Stark
 *  @copyright Copyright (C) 2013  Adam Stark
 *
 * This file is part of the 'Gist' audio analysis library
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
//=======================================================================

#include <mir_classical_ports/gist/Yin.h>

namespace mir_classical_ports::gist {

//===========================================================
template <class T>
Yin<T>::Yin (int samplingFrequency)
{
    fs = samplingFrequency;
    setMaxFrequency (1500);
    prevPeriodEstimate = 1.0;
}

//===========================================================
template <class T>
void Yin<T>::setSamplingFrequency (int samplingFrequency)
{
    int oldFs = fs;
    fs = samplingFrequency;
    minPeriod = ((float) fs) / ((float) oldFs) * minPeriod;
}

//===========================================================
template <class T>
void Yin<T>::setMaxFrequency (T maxFreq)
{
    T minPeriodFloating;
    
    // if maxFrequency is zero or less than 200Hz, assume a bug
    // and set it to an arbitrary value fo 2000Hz
    if (maxFreq <= 200)
        maxFreq = 2000.;

    minPeriodFloating = ((T) fs) / maxFreq;
    minPeriod = (int) ceil (minPeriodFloating);
}

//===========================================================
template <class T>
T Yin<T>::pitchYin (const std::vector<T>& frame)
{
    unsigned long period;
    T fPeriod;
    
    // steps 1, 2 and 3 of the Yin algorithm
    // get the difference function ("delta")
    cumulativeMeanNormalisedDifferenceFunction (frame);
    
    // first, see if the previous period estimate has a minima
    long continuityPeriod = searchForOtherRecentMinima (delta);
    
    // if there is no minima at the previous period estimate
    if (continuityPeriod == -1)
    {
        // then estimate the period from the function
        period = getPeriodCandidate(delta);
    }
    else // if there was a minima at the previous period estimate
    {
        // go with that
        period = (unsigned long)continuityPeriod;
    }
    
    // check that we can interpolate (i.e. that period isn't first or last element)
    if ((period > 0) && (period < (delta.size() - 1)))
    {
        // parabolic interpolation
        fPeriod = parabolicInterpolation (period,delta[period-1],delta[period],delta[period+1]);
    }
    else // if no interpolation is possible
    {
        // just use the period "as is"
        fPeriod = (T) period;
    }
    
    // store the previous period estimate for later
    prevPeriodEstimate = fPeriod;
    
    return periodToPitch (fPeriod);
}

//===========================================================
namespace {
template<class T> T squaredDifference(const std::vector<T>& frame,std::size_t half,std::size_t lag) {
    T result=0.;for(std::size_t j=0;j<half;++j){T difference=frame[j]-frame[j+lag];result+=difference*difference;}return result;
}
}
template<class T> void Yin<T>::cumulativeMeanNormalisedDifferenceFunction(const std::vector<T>& frame) {
    T cumulative=0.;std::size_t half=frame.size()/2;delta.resize(half);
    for(std::size_t lag=0;lag<half;++lag){delta[lag]=squaredDifference(frame,half,lag);cumulative=cumulative+delta[lag];if(cumulative>0)delta[lag]=delta[lag]*lag/cumulative;}
    delta[0]=1.;
}

//===========================================================
template<class T> unsigned long Yin<T>::getPeriodCandidate(const std::vector<T>& values) {
    T minimum=100000;unsigned long index=0;
    for(unsigned long i=30;i<values.size()-1;++i){
        if(values[i]<minimum){minimum=values[i];index=i;}
        if(values[i]<.1 && values[i]<values[i-1] && values[i]<values[i+1])return i;
    }
    return index;
}

//===========================================================
template <class T>
T Yin<T>::parabolicInterpolation (unsigned long period, T y1, T y2, T y3)
{
    // if all elements are the same, our interpolation algorithm
    // will end up with a divide-by-zero, so just return the original
    // period without interpolation
    if ((y3 == y2) && (y2 == y1))
    {
        return (T) period;
    }
    else
    {
        T newPeriod = ((T)period) + (y3 - y1) / (2. * (2 * y2 - y3 - y1));
        return newPeriod;
    }
}

//===========================================================
template <class T>
long Yin<T>::searchForOtherRecentMinima (const std::vector<T>& delta)
{
    long newMinima = -1;
    
    long prevEst;
    
    prevEst = (long) round(prevPeriodEstimate);
    
    for (long i = prevEst - 1; i <= prevEst + 1; i++)
    {
        if ((i > 0) && (i < static_cast<long> (delta.size() - 1)))
        {
            if ((delta[i] < delta[i - 1]) && (delta[i] < delta[i + 1]))
            {
                newMinima = i;
            }
        }
    }
    
    return newMinima;
    
}

//===========================================================
template <class T>
T Yin<T>::periodToPitch (T period)
{
    return ((T) fs) / period;
}

//===========================================================
template class Yin<float>;
template class Yin<double>;

}
