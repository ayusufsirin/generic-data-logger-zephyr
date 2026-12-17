FROM python:3.12-slim

WORKDIR /app

# Cache heavy Python/Rust dependencies (numpy, scipy, rerun-sdk) separately from app code
RUN pip install --no-cache-dir \
    "numpy>=1.26,<3" \
    "scipy>=1.12,<2" \
    "paho-mqtt>=2.0,<3" \
    "rerun-sdk>=0.20" \
    "pytest>=8.0"

COPY pyproject.toml ./
COPY src ./src
COPY tests ./tests

RUN pip install --no-cache-dir --no-deps -e .

EXPOSE 9090 9876

ENTRYPOINT ["gdl-motion"]

